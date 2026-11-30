#include <application.hpp>
#include <spanning_forest_application.hpp>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <iterator>
#include <application_limits.hpp>
#include <memory>
#include <numbers>
#include <thread>
#include <wx/dcbuffer.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/spinctrl.h>
#include <wx/weakref.h>
#include <wx/wx.h>

wxString convertToWxString(std::string_view value) {
    return wxString::FromUTF8(value.data(), value.size());
}

std::string convertToUtf8(const wxString& value) {
    return value.ToStdString(wxConvUTF8);
}

template <class Catalog, class Id>
void fillChoice(wxChoice& choice, const Catalog& entries, Id selected) {
    choice.Clear();
    for (std::size_t i = 0; i < std::size(entries); ++i) {
        const auto& entry = entries[i];
        const auto index = choice.Append(convertToWxString(entry.displayName));
        if (entry.id == selected) {
            choice.SetSelection(static_cast<int>(index));
        }
    }
}

template <class Catalog>
auto readChoice(const wxChoice& choice, const Catalog& entries, std::string_view field)
    -> Result<decltype(entries[0].id)> {
    const auto index = choice.GetSelection();
    if (index < 0 || static_cast<std::size_t>(index) >= std::size(entries)) {
        return failure(
            GraphErrorCode::InvalidParameters, "Select a valid " + std::string(field) + ".");
    }
    return entries[static_cast<std::size_t>(index)].id;
}

struct TableColumn {
    long index;
    std::string_view caption;
    int width;
};

// wxWidgets владеет дочерними окнами. Поля хранят слабые ссылки с отслеживанием их удаления
template <class T, class... Args>
wxWeakRef<T> createControl(wxWindow& parent, Args&&... args) {
    auto owned = std::make_unique<T>(&parent, std::forward<Args>(args)...);
    wxWeakRef<T> reference(owned.get());
    (void)owned.release();
    return reference;
}

template <class TSizer>
void addSizer(wxSizer& parent,
    std::unique_ptr<TSizer> child,
    int proportion = 0,
    int flags = wxEXPAND,
    int border = 0) {
    parent.Add(child.get(), proportion, flags, border);
    (void)child.release();
}

void addLabel(wxWindow& parent, wxSizer& sizer, const wxString& value, int flags = wxRIGHT) {
    auto item = createControl<wxStaticText>(parent, wxID_ANY, value);
    sizer.Add(item.get(), 0, flags, 8);
}

template <class T>
Result<T> parseNumber(wxString value, std::string_view field) {
    auto inputText = convertToUtf8(value.Trim().Trim(false));
    T parsed{};
    const auto result =
        std::from_chars(inputText.data(), inputText.data() + inputText.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != inputText.data() + inputText.size()) {
        return failure(GraphErrorCode::InvalidParameters, "Invalid " + std::string(field) + ".");
    }
    return parsed;
}

struct GenerationControls {
    wxWeakRef<wxSpinCtrl> count;
    wxWeakRef<wxChoice> topology;
    wxWeakRef<wxTextCtrl> edgeProbability, seed;

    void create(wxWindow& parent, wxSizer& sizer) {
        const GenerationParameters defaults;
        auto fields = std::make_unique<wxFlexGridSizer>(2, 6, 6);
        fields->AddGrowableCol(1);
        addLabel(parent, *fields, "Vertices / max. size", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        count = createControl<wxSpinCtrl>(parent, wxID_ANY);
        count->SetRange(0, static_cast<int>(ApplicationLimits::maxGeneratedVertices));
        count->SetValue(static_cast<int>(defaults.vertexCount));
        fields->Add(count.get(), 1, wxEXPAND);
        addLabel(parent, *fields, "Topology", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        topology = createControl<wxChoice>(parent, wxID_ANY);
        fillChoice(*topology, topologyCatalog, defaults.topology);
        fields->Add(topology.get(), 1, wxEXPAND);
        addLabel(parent, *fields, "Edge probability", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        edgeProbability = createControl<wxTextCtrl>(
            parent, wxID_ANY, convertToWxString(std::format("{}", defaults.edgeProbability)));
        fields->Add(edgeProbability.get(), 1, wxEXPAND);
        addLabel(parent, *fields, "Seed", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        seed = createControl<wxTextCtrl>(
            parent, wxID_ANY, convertToWxString(std::to_string(defaults.seed)));
        fields->Add(seed.get(), 1, wxEXPAND);
        addSizer(sizer, std::move(fields), 0, wxEXPAND | wxBOTTOM, 8);
        topology->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
            updateRandomControls();
        });
        updateRandomControls();
    }

    void updateRandomControls() {
        const auto selected = readChoice(*topology, topologyCatalog, "topology");
        bool enabled = false;
        if (selected) {
            const auto entry = findTopologyDescriptor(*selected);
            enabled = entry && entry->get().usesRandomParameters;
        }
        edgeProbability->Enable(enabled);
        seed->Enable(enabled);
    }

    Result<GenerationParameters> read() const {
        auto selectedTopology = readChoice(*topology, topologyCatalog, "topology");
        if (!selectedTopology) {
            return std::unexpected(selectedTopology.error());
        }
        auto entry = findTopologyDescriptor(*selectedTopology);
        if (!entry) {
            return std::unexpected(entry.error());
        }
        GenerationParameters parameters;
        parameters.vertexCount = static_cast<std::size_t>(count->GetValue());
        parameters.topology = *selectedTopology;
        if (entry->get().usesRandomParameters) {
            auto parsedEdgeProbability =
                parseNumber<double>(edgeProbability->GetValue(), "probability");
            auto parsedSeed = parseNumber<std::uint32_t>(seed->GetValue(), "seed");
            if (!parsedEdgeProbability) {
                return std::unexpected(parsedEdgeProbability.error());
            }
            if (!parsedSeed) {
                return std::unexpected(parsedSeed.error());
            }
            parameters.edgeProbability = *parsedEdgeProbability;
            parameters.seed = *parsedSeed;
        }
        return parameters;
    }
};

class GraphCanvas final : public wxPanel {
    static constexpr std::size_t maxDrawnVertices = 200;
    static constexpr int vertexRadius = 15;
    static constexpr double hueStep = 0.61803398875;
    static constexpr double colorSaturation = 0.42;
    static constexpr double colorBrightness = 0.96;

    const UndirectedGraphBase<VertexData>& graph_;
    std::function<std::optional<std::size_t>(VertexId)> vertexColor_;
    std::function<bool(EdgeId)> selectedEdge_;
    std::function<wxString(EdgeId)> edgeLabel_;
    const bool& busy_;

    struct Position {
        int x, y;
    };

    static wxColour colorForIndex(std::size_t index) {
        const auto rgb = wxImage::HSVtoRGB(
            wxImage::HSVValue(std::fmod(static_cast<double>(index) * hueStep, 1.0),
                colorSaturation,
                colorBrightness));
        return wxColour(rgb.red, rgb.green, rgb.blue);
    }

    void paint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(wxColour(250, 251, 253)));
        dc.Clear();
        dc.SetTextForeground(wxColour(40, 45, 55));
        if (busy_) {
            dc.DrawText("Working...", 18, 18);
            return;
        }
        const auto& graph = graph_;
        const auto count = graph.vertexCount();
        if (count == 0) {
            dc.DrawText("Add vertices or generate a graph to begin.", 18, 18);
            return;
        }
        if (count > maxDrawnVertices) {
            dc.DrawText(wxString::Format("Drawing is available for up to %zu vertices.\n"
                                         "Use the tables to inspect the graph data.",
                            maxDrawnVertices),
                18,
                18);
            return;
        }
        const auto size = GetClientSize();
        const auto radius = std::max(10, std::min(size.x, size.y) / 2 - 36);
        ArraySequence<Position> positions;
        auto reserved = positions.reserve(count);
        if (!reserved) {
            dc.DrawText(convertToWxString(formatError(reserved.error())), 18, 18);
            return;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const double angle =
                2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(count) -
                std::numbers::pi / 2;
            positions
                .push_back(
                    {size.x / 2 + (count == 1 ? 0 : static_cast<int>(radius * std::cos(angle))),
                        size.y / 2 + (count == 1 ? 0 : static_cast<int>(radius * std::sin(angle)))})
                .value();
        }
        const auto ids = graph.vertexIds();
        dc.SetPen(wxPen(wxColour(175, 184, 198), 1));
        for (const auto id : graph.edgeIds()) {
            const auto& edge = graph.edge(id)->get();
            const auto first = *findVertexPositionById(ids, edge.firstVertexId);
            const auto second = *findVertexPositionById(ids, edge.secondVertexId);
            dc.DrawLine(
                positions[first].x, positions[first].y, positions[second].x, positions[second].y);
        }
        // Выбранные ребра рисуются поверх исходных, чтобы оставаться различимыми
        if (selectedEdge_) {
            dc.SetPen(wxPen(wxColour(30, 145, 80), 3));
            for (const auto id : graph.edgeIds()) {
                if (!selectedEdge_(id))
                    continue;
                const auto& edge = graph.edge(id)->get();
                const auto first = *findVertexPositionById(ids, edge.firstVertexId);
                const auto second = *findVertexPositionById(ids, edge.secondVertexId);
                dc.DrawLine(positions[first].x,
                    positions[first].y,
                    positions[second].x,
                    positions[second].y);
            }
        }
        if (edgeLabel_) {
            for (const auto id : graph.edgeIds()) {
                const auto& edge = graph.edge(id)->get();
                const auto first = *findVertexPositionById(ids, edge.firstVertexId);
                const auto second = *findVertexPositionById(ids, edge.secondVertexId);
                dc.DrawText(edgeLabel_(id),
                    (positions[first].x + positions[second].x) / 2,
                    (positions[first].y + positions[second].y) / 2);
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto color = vertexColor_ ? vertexColor_(ids[i]) : std::nullopt;
            dc.SetBrush(wxBrush(color ? colorForIndex(*color) : wxColour(224, 232, 245)));
            dc.SetPen(wxPen(wxColour(75, 87, 110), 1));
            dc.DrawCircle(positions[i].x, positions[i].y, vertexRadius);
            const auto id = wxString::Format("%zu", ids[i]);
            const auto extent = dc.GetTextExtent(id);
            dc.DrawText(id, positions[i].x - extent.x / 2, positions[i].y - extent.y / 2);
        }
    }

public:
    GraphCanvas(wxWindow* parent, const UndirectedGraphBase<VertexData>& graph, const bool& busy)
        : wxPanel(parent), graph_(graph), busy_(busy) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(350, 260));
        Bind(wxEVT_PAINT, &GraphCanvas::paint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
            Refresh();
            event.Skip();
        });
    }

    GraphCanvas(wxWindow* parent, const GraphApplication& application, const bool& busy)
        : GraphCanvas(parent, application.graph(), busy) {
        vertexColor_ = [&application](VertexId id) -> std::optional<std::size_t> {
            if (!application.coloring())
                return std::nullopt;
            auto color = application.coloring()->color(id);
            return color ? std::optional<std::size_t>(*color) : std::nullopt;
        };
    }

    GraphCanvas(wxWindow* parent, const SpanningForestApplication& application, const bool& busy)
        : GraphCanvas(parent, application.graph(), busy) {
        selectedEdge_ = [&application](EdgeId id) {
            if (application.computation()) {
                for (const auto selected : application.computation()->forest.edgeIds)
                    if (selected == id)
                        return true;
            }
            return false;
        };
        edgeLabel_ = [&application](EdgeId id) {
            return convertToWxString(std::format("{:.6g}", application.graph().weight(id)->get()));
        };
    }
};

class VertexTable final : public wxListCtrl {
    enum Column : long { Vertex, Label, Degree, Color, Step, Neighbors };

    const GraphApplication& application_;
    const bool& busy_;
    ArraySequence<VertexId> vertexIds_;
    ArraySequence<std::size_t> processingSteps_;

    wxString OnGetItemText(long row, long column) const override {
        if (busy_) {
            return {};
        }
        const auto position = static_cast<std::size_t>(row);
        if (position >= vertexIds_.size())
            return {};
        const auto id = vertexIds_[position];
        const auto& graph = application_.graph();
        if (!graph.containsVertex(id)) {
            return {};
        }
        const auto& neighbors = graph.neighbors(id)->get();
        switch (column) {
        case Column::Vertex:
            return wxString::Format("%zu", id);
        case Column::Label:
            return convertToWxString(graph.vertex(id)->get().data.label);
        case Column::Degree:
            return wxString::Format("%zu", neighbors.size());
        case Column::Color:
            return application_.coloring()
                ? wxString::Format("C%zu", *application_.coloring()->color(id))
                : "—";
        case Column::Step:
            return application_.coloring() ? wxString::Format("%zu", processingSteps_[position] + 1)
                                           : "—";
        case Column::Neighbors: {
            wxString list;
            for (std::size_t i = 0; i < neighbors.size(); ++i) {
                if (i) {
                    list += ", ";
                }
                list += wxString::Format("%zu", neighbors[i].neighborId);
            }
            return list;
        }
        default:
            return {};
        }
    }

public:
    VertexTable(wxWindow* parent, const GraphApplication& application, const bool& busy)
        : wxListCtrl(
              parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
              wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL),
          application_(application), busy_(busy) {
        constexpr TableColumn columns[] = {{Column::Vertex, "Vertex", 75},
            {Column::Label, "Label", 160},
            {Column::Degree, "Degree", 75},
            {Column::Color, "Color", 75},
            {Column::Step, "Step", 75},
            {Column::Neighbors, "Neighbors", 400}};
        for (const auto& column : columns) {
            InsertColumn(
                column.index, convertToWxString(column.caption), wxLIST_FORMAT_LEFT, column.width);
        }
        SetMinSize(wxSize(350, 180));
    }

    std::optional<VertexId> vertexIdAt(long row) const {
        if (row < 0 || static_cast<std::size_t>(row) >= vertexIds_.size())
            return std::nullopt;
        return vertexIds_[static_cast<std::size_t>(row)];
    }

    void selectVertex(std::optional<VertexId> id, bool ensureVisible = false) {
        const auto position = id ? findVertexPositionById(vertexIds_, *id) : std::nullopt;
        const auto selectedRow = GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
        const auto targetRow = position ? static_cast<long>(*position) : -1;
        if (selectedRow == targetRow)
            return;
        if (selectedRow >= 0)
            SetItemState(selectedRow, 0, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
        if (targetRow >= 0) {
            SetItemState(targetRow, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
            if (ensureVisible)
                EnsureVisible(targetRow);
        }
    }

    void update() {
        selectVertex(std::nullopt);
        vertexIds_ = application_.graph().vertexIds();
        const auto count = application_.graph().vertexCount();
        processingSteps_ = ArraySequence<std::size_t>(count, 0);
        if (application_.coloring()) {
            const auto& processingOrder = application_.coloring()->processingOrder;
            for (std::size_t i = 0; i < count; ++i) {
                processingSteps_[*findVertexPositionById(vertexIds_, processingOrder[i])] = i;
            }
        }
        SetItemCount(static_cast<long>(count));
        Refresh();
    }
};

class WeightedEdgeTable final : public wxListCtrl {
    enum Column : long { Id, FirstVertex, SecondVertex, Weight, Selected };

    const SpanningForestApplication& application_;
    const bool& busy_;
    ArraySequence<EdgeId> edgeIds_;
    ArraySequence<EdgeId> selectedIds_;

    bool isSelected(EdgeId id) const {
        std::size_t first = 0, last = selectedIds_.size();
        while (first < last) {
            const auto middle = first + (last - first) / 2;
            if (selectedIds_[middle] < id)
                first = middle + 1;
            else
                last = middle;
        }
        return first < selectedIds_.size() && selectedIds_[first] == id;
    }

    wxString OnGetItemText(long row, long column) const override {
        if (busy_ || row < 0 || static_cast<std::size_t>(row) >= edgeIds_.size())
            return {};
        const auto id = edgeIds_[static_cast<std::size_t>(row)];
        auto found = application_.graph().edge(id);
        if (!found)
            return {};
        const auto& edge = found->get();
        switch (column) {
        case Id:
            return wxString::Format("%zu", id);
        case FirstVertex:
            return wxString::Format("%zu", edge.firstVertexId);
        case SecondVertex:
            return wxString::Format("%zu", edge.secondVertexId);
        case Weight:
            return convertToWxString(
                std::format("{:.12g}", application_.graph().weight(id)->get()));
        case Selected:
            return application_.computation() ? (isSelected(id) ? "Yes" : "No") : "—";
        default:
            return {};
        }
    }

public:
    WeightedEdgeTable(
        wxWindow* parent, const SpanningForestApplication& application, const bool& busy)
        : wxListCtrl(
              parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_VIRTUAL),
          application_(application), busy_(busy) {
        constexpr TableColumn columns[] = {{Id, "Edge ID", 85},
            {FirstVertex, "First vertex", 110},
            {SecondVertex, "Second vertex", 110},
            {Weight, "Weight", 130},
            {Selected, "Selected", 100}};
        for (const auto& column : columns)
            InsertColumn(
                column.index, convertToWxString(column.caption), wxLIST_FORMAT_LEFT, column.width);
        SetMinSize(wxSize(350, 180));
    }

    void update() {
        edgeIds_ = application_.graph().edgeIds();
        selectedIds_.clear();
        if (application_.computation()) {
            selectedIds_ = application_.computation()->forest.edgeIds;
            heapSort(selectedIds_);
        }
        SetItemCount(static_cast<long>(edgeIds_.size()));
        Refresh();
    }
};

class MainFrame final : public wxFrame {
    enum ComparisonColumn : long { Vertices, Edges, Algorithm, MedianTime, Colors };

    GraphApplication graphApplication_;
    SpanningForestApplication spanningApplication_;
    wxWeakRef<wxPanel> spanningPanel_;
    wxWeakRef<GraphCanvas> spanningCanvas_;
    wxWeakRef<WeightedEdgeTable> spanningTable_;
    wxWeakRef<wxStaticText> spanningSummary_;
    wxWeakRef<wxTextCtrl> initialWeightInput_, edgeIdInput_, edgeWeightInput_;
    bool busy_ = false;
    bool closeRequested_ = false;
    std::filesystem::path currentPath_;
    wxWeakRef<wxNotebook> notebook_;
    std::size_t comparisonPageIndex_{};
    wxWeakRef<wxPanel> graphPanel_, comparisonPanel_;
    wxWeakRef<GraphCanvas> graphCanvas_;
    wxWeakRef<VertexTable> vertexTable_;
    wxWeakRef<wxStaticText> graphSummary_;
    wxWeakRef<wxTextCtrl> newVertexLabel_, vertexIdInput_, vertexLabelInput_;
    wxWeakRef<wxTextCtrl> firstVertexIdInput_, secondVertexIdInput_;
    wxWeakRef<wxButton> applyVertexLabelButton_, removeVertexButton_;
    std::optional<VertexId> editedVertexId_;
    wxWeakRef<wxChoice> algorithm_;
    wxWeakRef<wxSpinCtrl> repetitionCount_, seriesPointCount_;
    wxWeakRef<wxListCtrl> benchmarkTable_;
    GenerationControls generationControls_, seriesGenerationControls_;
    std::jthread worker_;

    void showError(const GraphError& error) {
        wxMessageBox(convertToWxString(formatError(error)), "DOR3", wxOK | wxICON_ERROR, this);
    }

    template <class Action>
    void executeWithErrorHandling(Action&& action) {
        try {
            action();
        } catch (const std::exception& error) {
            showError({GraphErrorCode::Unexpected, error.what()});
        }
    }

    template <class Action>
    wxWeakRef<wxButton> addButton(
        wxWindow& parent, wxSizer& sizer, const wxString& caption, Action action) {
        auto item = createControl<wxButton>(parent, wxID_ANY, caption);
        sizer.Add(item.get(), 0, wxEXPAND | wxBOTTOM, 6);
        item->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent&) {
            executeWithErrorHandling(action);
        });
        return item;
    }

    void updateVertexEditor(bool reloadLabel = false) {
        if (busy_)
            return;
        const auto parsed = parseNumber<VertexId>(vertexIdInput_->GetValue(), "vertex ID");
        const auto id = parsed && graphApplication_.graph().containsVertex(*parsed)
            ? std::optional<VertexId>(*parsed) : std::nullopt;
        const bool changed = id != editedVertexId_;
        if (changed || reloadLabel) {
            vertexLabelInput_->ChangeValue(id
                ? convertToWxString(graphApplication_.graph().vertex(*id)->get().data.label)
                : wxString{});
        }
        editedVertexId_ = id;
        vertexLabelInput_->Enable(id.has_value());
        applyVertexLabelButton_->Enable(id.has_value());
        removeVertexButton_->Enable(id.has_value());
        vertexTable_->selectVertex(id, changed);
    }

    void refresh() {
        spanningCanvas_->Refresh();
        spanningTable_->update();
        wxString spanningSummary = wxString::Format("Vertices: %zu   Edges: %zu",
            spanningApplication_.graph().vertexCount(),
            spanningApplication_.graph().edgeCount());
        if (spanningApplication_.computation()) {
            const auto& result = *spanningApplication_.computation();
            spanningSummary += convertToWxString(
                std::format("   Components: {}   Total weight: {:.12g}   Time: {:.3f} µs",
                    result.forest.componentCount,
                    result.totalWeight,
                    result.elapsedMicroseconds));
        }
        spanningSummary_->SetLabel(spanningSummary);
        graphCanvas_->Refresh();
        vertexTable_->update();
        updateVertexEditor();
        wxString summary = wxString::Format("Vertices: %zu   Edges: %zu",
            graphApplication_.graph().vertexCount(),
            graphApplication_.graph().edgeCount());
        if (graphApplication_.coloring()) {
            summary += wxString::Format(
                "   Colors: %zu   Validated", graphApplication_.coloring()->colorCount);
        }
        graphSummary_->SetLabel(summary);
        benchmarkTable_->DeleteAllItems();
        const auto& rows = graphApplication_.benchmarkResults();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            const auto index = benchmarkTable_->InsertItem(static_cast<long>(i), wxEmptyString);
            benchmarkTable_->SetItem(
                index, ComparisonColumn::Vertices, wxString::Format("%zu", row.vertexCount));
            benchmarkTable_->SetItem(
                index, ComparisonColumn::Edges, wxString::Format("%zu", row.edgeCount));
            benchmarkTable_->SetItem(index,
                ComparisonColumn::Algorithm,
                convertToWxString(coloringAlgorithmName(row.algorithm)));
            benchmarkTable_->SetItem(index,
                ComparisonColumn::MedianTime,
                wxString::Format("%.3f", row.medianMicroseconds));
            benchmarkTable_->SetItem(
                index, ComparisonColumn::Colors, wxString::Format("%zu", row.colorCount));
        }
        SetStatusText(currentPath_.empty() ? "Ready" : convertToWxString(currentPath_.string()));
        SetTitle(graphApplication_.isModified() ? "DOR3 — Graph algorithms *"
                                                : "DOR3 — Graph algorithms");
        Layout();
    }

    void setActionsEnabled(bool enabled) {
        graphPanel_->Enable(enabled);
        comparisonPanel_->Enable(enabled);
        spanningPanel_->Enable(enabled);
        for (int id : {wxID_NEW, wxID_OPEN, wxID_SAVE, wxID_SAVEAS}) {
            GetMenuBar()->Enable(id, enabled);
        }
    }

    void setBusy(bool busy) {
        busy_ = busy;
        setActionsEnabled(!busy);
        spanningCanvas_->Refresh();
        spanningTable_->Refresh();
        graphCanvas_->Refresh();
        vertexTable_->Refresh();
        SetStatusText(busy             ? "Working..."
                : currentPath_.empty() ? "Ready"
                                       : convertToWxString(currentPath_.string()));
    }

    void runBackgroundTask(std::function<Result<void>()> action,
        bool showComparison = false,
        std::function<void()> onSuccess = {}) {
        if (busy_) {
            return;
        }
        auto task =
            [this, action = std::move(action), showComparison, onSuccess = std::move(onSuccess)] {
                Result<void> result;
                try {
                    result = action();
                } catch (const std::exception& error) {
                    result = failure(GraphErrorCode::Unexpected, error.what());
                }
                CallAfter([this, result = std::move(result), showComparison, onSuccess] {
                    executeWithErrorHandling([&] {
                        setBusy(false);
                        if (!result) {
                            showError(result.error());
                        } else {
                            if (onSuccess) {
                                onSuccess();
                            }
                            if (showComparison) {
                                notebook_->SetSelection(comparisonPageIndex_);
                            }
                        }
                        refresh();
                        if (closeRequested_) {
                            closeRequested_ = false;
                            Close();
                        }
                    });
                });
            };
        try {
            setBusy(true);
            worker_ = std::jthread(std::move(task));
        } catch (...) {
            setBusy(false);
            throw;
        }
    }

    bool confirmReplacement() {
        return graphApplication_.graph().vertexCount() == 0 ||
            wxMessageBox(graphApplication_.isModified()
                    ? "Replace the current graph? Unsaved changes will be lost."
                    : "Replace the current graph?",
                "DOR3",
                wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
                this) == wxYES;
    }

    bool save(bool choosePath) {
        auto path = currentPath_;
        if (choosePath || path.empty()) {
            wxFileDialog dialog(this,
                "Save graph",
                "",
                "graph.graph",
                "Graph files (*.graph)|*.graph|All files|*",
                wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (dialog.ShowModal() != wxID_OK) {
                return false;
            }
            path = convertToUtf8(dialog.GetPath());
        }
        auto result = graphApplication_.save(path);
        if (!result) {
            showError(result.error());
            return false;
        }
        currentPath_ = path;
        refresh();
        return true;
    }

    void open() {
        wxFileDialog dialog(this,
            "Open graph",
            "",
            "",
            "Graph files (*.graph)|*.graph|All files|*",
            wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dialog.ShowModal() != wxID_OK || !confirmReplacement()) {
            return;
        }
        const auto path = std::filesystem::path(convertToUtf8(dialog.GetPath()));
        runBackgroundTask(
            [this, path] {
                return graphApplication_.open(path);
            },
            false,
            [this, path] {
                currentPath_ = path;
                vertexIdInput_->Clear();
            });
    }

    void changeEdge(bool remove) {
        auto first = parseNumber<VertexId>(firstVertexIdInput_->GetValue(), "first vertex");
        auto second = parseNumber<VertexId>(secondVertexIdInput_->GetValue(), "second vertex");
        if (!first) {
            showError(first.error());
            return;
        }
        if (!second) {
            showError(second.error());
            return;
        }
        const auto result = remove ? graphApplication_.removeEdge(*first, *second)
                                   : graphApplication_.addEdge(*first, *second);
        if (!result) {
            showError(result.error());
        } else {
            refresh();
        }
    }

    void buildGraphPage(wxNotebook& notebook) {
        graphPanel_ = createControl<wxPanel>(notebook, wxID_ANY);
        auto root = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        auto tools = std::make_unique<wxBoxSizer>(wxVERTICAL);
        addLabel(*graphPanel_, *tools, "New vertex label");
        newVertexLabel_ = createControl<wxTextCtrl>(*graphPanel_, wxID_ANY);
        newVertexLabel_->SetHint("Label for the new vertex");
        tools->Add(newVertexLabel_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addButton(*graphPanel_, *tools, "Add vertex", [this] {
            auto result = graphApplication_.addVertex(convertToUtf8(newVertexLabel_->GetValue()));
            if (!result) {
                showError(result.error());
            } else {
                refresh();
                vertexIdInput_->SetValue(convertToWxString(std::to_string(*result)));
            }
        });
        tools->AddSpacer(10);
        addLabel(*graphPanel_, *tools, "Edge endpoints");
        auto edge = std::make_unique<wxFlexGridSizer>(2, 6, 6);
        edge->AddGrowableCol(0);
        edge->AddGrowableCol(1);
        addLabel(*graphPanel_, *edge, "First vertex ID");
        addLabel(*graphPanel_, *edge, "Second vertex ID");
        firstVertexIdInput_ = createControl<wxTextCtrl>(
            *graphPanel_, wxID_ANY, "0", wxDefaultPosition, wxSize(90, -1));
        secondVertexIdInput_ = createControl<wxTextCtrl>(
            *graphPanel_, wxID_ANY, "1", wxDefaultPosition, wxSize(90, -1));
        edge->Add(firstVertexIdInput_.get(), 1, wxEXPAND);
        edge->Add(secondVertexIdInput_.get(), 1, wxEXPAND);
        addSizer(*tools, std::move(edge), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        auto edgeActions = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        addButton(*graphPanel_, *edgeActions, "Add edge", [this] {
            changeEdge(false);
        });
        edgeActions->AddSpacer(6);
        addButton(*graphPanel_, *edgeActions, "Remove edge", [this] {
            changeEdge(true);
        });
        addSizer(*tools, std::move(edgeActions));
        tools->AddSpacer(10);
        addLabel(*graphPanel_, *tools, "Generate graph");
        tools->AddSpacer(8);
        generationControls_.create(*graphPanel_, *tools);
        addButton(*graphPanel_, *tools, "Generate", [this] {
            auto parameters = generationControls_.read();
            if (!parameters) {
                showError(parameters.error());
                return;
            }
            if (!confirmReplacement()) {
                return;
            }
            runBackgroundTask(
                [this, parameters = *parameters] {
                    return graphApplication_.generate(parameters);
                },
                false,
                [this] {
                    currentPath_.clear();
                    vertexIdInput_->Clear();
                });
        });
        tools->AddSpacer(10);
        addLabel(*graphPanel_, *tools, "Coloring algorithm");
        tools->AddSpacer(8);
        algorithm_ = createControl<wxChoice>(*graphPanel_, wxID_ANY);
        fillChoice(*algorithm_, coloringAlgorithmCatalog<Graph>, ColoringAlgorithm::Sequential);
        tools->Add(algorithm_.get(), 0, wxEXPAND | wxBOTTOM, 6);
        addButton(*graphPanel_, *tools, "Color graph", [this] {
            auto selectedAlgorithm =
                readChoice(*algorithm_, coloringAlgorithmCatalog<Graph>, "algorithm");
            if (!selectedAlgorithm) {
                showError(selectedAlgorithm.error());
                return;
            }
            runBackgroundTask([this, algorithm = *selectedAlgorithm] {
                return graphApplication_.computeColoring(algorithm);
            });
        });
        addButton(*graphPanel_, *tools, "Compare algorithms", [this] {
            const auto repetitionCount = static_cast<std::size_t>(repetitionCount_->GetValue());
            runBackgroundTask(
                [this, repetitionCount] {
                    return graphApplication_.compareAlgorithms(repetitionCount);
                },
                true);
        });
        auto note = createControl<wxStaticText>(*graphPanel_,
            wxID_ANY,
            "Vertex IDs are stable; gaps are allowed.\nGreedy methods do "
            "not guarantee\nthe minimum number of colors.");
        tools->Add(note.get(), 0, wxTOP, 8);
        addSizer(*root, std::move(tools), 0, wxEXPAND | wxALL, 12);
        auto view = std::make_unique<wxBoxSizer>(wxVERTICAL);
        graphSummary_ = createControl<wxStaticText>(*graphPanel_, wxID_ANY, "");
        view->Add(graphSummary_.get(), 0, wxBOTTOM, 8);
        graphCanvas_ = createControl<GraphCanvas>(*graphPanel_, graphApplication_, busy_);
        view->Add(graphCanvas_.get(), 3, wxEXPAND | wxBOTTOM, 8);
        auto editor = std::make_unique<wxStaticBoxSizer>(wxVERTICAL, graphPanel_.get(), "Edit vertex");
        auto& editorParent = *editor->GetStaticBox();
        auto target = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        addLabel(editorParent, *target, "Vertex ID", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        vertexIdInput_ = createControl<wxTextCtrl>(
            editorParent, wxID_ANY, "", wxDefaultPosition, wxSize(85, -1));
        vertexIdInput_->SetHint("ID");
        vertexIdInput_->SetToolTip("Enter an existing vertex ID, or select a row in the table.");
        target->Add(vertexIdInput_.get(), 0, wxRIGHT, 12);
        addLabel(editorParent, *target, "or select a row below.", wxALIGN_CENTER_VERTICAL);
        addSizer(*editor, std::move(target), 0, wxEXPAND | wxTOP, 6);
        auto fields = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        addLabel(editorParent, *fields, "Label", wxALIGN_CENTER_VERTICAL | wxRIGHT);
        vertexLabelInput_ = createControl<wxTextCtrl>(editorParent, wxID_ANY);
        fields->Add(vertexLabelInput_.get(), 1, wxRIGHT, 8);
        applyVertexLabelButton_ = addButton(editorParent, *fields, "Apply label", [this] {
            if (!editedVertexId_)
                return;
            auto result = graphApplication_.setVertexData(
                *editedVertexId_, convertToUtf8(vertexLabelInput_->GetValue()));
            if (!result)
                showError(result.error());
            else {
                updateVertexEditor(true);
                refresh();
            }
        });
        fields->AddSpacer(6);
        removeVertexButton_ = addButton(editorParent, *fields, "Remove vertex", [this] {
            if (!editedVertexId_)
                return;
            runBackgroundTask(
                [this, id = *editedVertexId_] {
                    return graphApplication_.removeVertex(id);
                },
                false,
                [this] {
                    vertexIdInput_->Clear();
                });
        });
        addSizer(*editor, std::move(fields), 0, wxEXPAND | wxTOP, 6);
        addSizer(*view, std::move(editor), 0, wxEXPAND | wxBOTTOM, 8);
        vertexTable_ = createControl<VertexTable>(*graphPanel_, graphApplication_, busy_);
        view->Add(vertexTable_.get(), 2, wxEXPAND);
        vertexIdInput_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            executeWithErrorHandling([this] {
                updateVertexEditor();
            });
        });
        vertexTable_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event) {
            if (busy_)
                return;
            executeWithErrorHandling([&] {
                const auto id = vertexTable_->vertexIdAt(event.GetIndex());
                if (id) {
                    vertexIdInput_->ChangeValue(convertToWxString(std::to_string(*id)));
                    updateVertexEditor();
                }
            });
        });
        addSizer(*root, std::move(view), 1, wxEXPAND | wxALL, 12);
        graphPanel_->SetSizer(root.release());
        notebook.AddPage(graphPanel_.get(), "Graph");
    }

    void buildComparisonPage(wxNotebook& notebook) {
        comparisonPanel_ = createControl<wxPanel>(notebook, wxID_ANY);
        auto root = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        auto tools = std::make_unique<wxBoxSizer>(wxVERTICAL);
        addLabel(*comparisonPanel_, *tools, "Comparison settings");
        tools->AddSpacer(8);
        addLabel(*comparisonPanel_, *tools, "Repetitions (median)");
        repetitionCount_ = createControl<wxSpinCtrl>(*comparisonPanel_, wxID_ANY);
        repetitionCount_->SetRange(1, static_cast<int>(ApplicationLimits::maxRepetitionCount));
        repetitionCount_->SetValue(static_cast<int>(BenchmarkDefaults::repetitionCount));
        tools->Add(repetitionCount_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addButton(*comparisonPanel_, *tools, "Compare current graph", [this] {
            const auto repetitionCount = static_cast<std::size_t>(repetitionCount_->GetValue());
            runBackgroundTask(
                [this, repetitionCount] {
                    return graphApplication_.compareAlgorithms(repetitionCount);
                },
                true);
        });
        tools->AddSpacer(12);
        addLabel(*comparisonPanel_, *tools, "Series for plotting");
        tools->AddSpacer(8);
        seriesGenerationControls_.create(*comparisonPanel_, *tools);
        addLabel(*comparisonPanel_, *tools, "Number of sizes");
        seriesPointCount_ = createControl<wxSpinCtrl>(*comparisonPanel_, wxID_ANY);
        seriesPointCount_->SetRange(1, static_cast<int>(ApplicationLimits::maxSeriesPointCount));
        seriesPointCount_->SetValue(static_cast<int>(BenchmarkDefaults::seriesPointCount));
        tools->Add(seriesPointCount_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addButton(*comparisonPanel_, *tools, "Compare size series", [this] {
            auto parameters = seriesGenerationControls_.read();
            if (!parameters) {
                showError(parameters.error());
                return;
            }
            const auto seriesPointCount = static_cast<std::size_t>(seriesPointCount_->GetValue());
            const auto repetitionCount = static_cast<std::size_t>(repetitionCount_->GetValue());
            runBackgroundTask(
                [this, parameters = *parameters, seriesPointCount, repetitionCount] {
                    return graphApplication_.compareSizeSeries(
                        parameters, seriesPointCount, repetitionCount);
                },
                true);
        });
        addButton(*comparisonPanel_, *tools, "Export CSV...", [this] {
            wxFileDialog dialog(this,
                "Export comparison",
                "",
                "comparison.csv",
                "CSV files (*.csv)|*.csv",
                wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (dialog.ShowModal() != wxID_OK) {
                return;
            }
            const auto result = exportBenchmarkCsv(
                graphApplication_.benchmarkResults(), convertToUtf8(dialog.GetPath()));
            if (!result) {
                showError(result.error());
            } else {
                SetStatusText("Comparison exported.");
            }
        });
        auto note = createControl<wxStaticText>(*comparisonPanel_,
            wxID_ANY,
            "All methods use the same graph.\nIncludes ordering and "
            "allocation;\nvalidation runs outside the timer.\n"
            "All displayed results are validated.\n\nSeries keeps "
            "the current graph.\nRows remain until the next comparison.");
        tools->Add(note.get(), 0, wxTOP, 10);
        addSizer(*root, std::move(tools), 0, wxEXPAND | wxALL, 12);
        benchmarkTable_ = createControl<wxListCtrl>(
            *comparisonPanel_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT);
        constexpr TableColumn columns[] = {{ComparisonColumn::Vertices, "Vertices", 100},
            {ComparisonColumn::Edges, "Edges", 100},
            {ComparisonColumn::Algorithm, "Algorithm", 190},
            {ComparisonColumn::MedianTime, "Median (µs)", 100},
            {ComparisonColumn::Colors, "Colors", 100}};
        for (const auto& column : columns) {
            benchmarkTable_->InsertColumn(
                column.index, convertToWxString(column.caption), wxLIST_FORMAT_LEFT, column.width);
        }
        root->Add(benchmarkTable_.get(), 1, wxEXPAND | wxALL, 12);
        comparisonPanel_->SetSizer(root.release());
        comparisonPageIndex_ = notebook.GetPageCount();
        notebook.AddPage(comparisonPanel_.get(), "Algorithm comparison");
    }

    void buildSpanningPage(wxNotebook& notebook) {
        spanningPanel_ = createControl<wxPanel>(notebook, wxID_ANY);
        auto root = std::make_unique<wxBoxSizer>(wxHORIZONTAL);
        auto tools = std::make_unique<wxBoxSizer>(wxVERTICAL);
        addLabel(*spanningPanel_, *tools, "Initial weight for all edges");
        initialWeightInput_ = createControl<wxTextCtrl>(*spanningPanel_, wxID_ANY, "1");
        tools->Add(initialWeightInput_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addButton(*spanningPanel_, *tools, "Copy current graph", [this] {
            auto weight = parseNumber<double>(initialWeightInput_->GetValue(), "initial weight");
            if (!weight) {
                showError(weight.error());
                return;
            }
            if (!std::isfinite(*weight)) {
                showError({GraphErrorCode::InvalidWeight, {}});
                return;
            }
            if (spanningApplication_.graph().vertexCount() &&
                wxMessageBox("Replace the weighted graph and its weights?",
                    "DOR3",
                    wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,
                    this) != wxYES)
                return;
            runBackgroundTask([this, weight = *weight] {
                return spanningApplication_.copyGraphWithInitialWeight(
                    graphApplication_.graph(), weight);
            });
        });
        tools->AddSpacer(12);
        addLabel(*spanningPanel_, *tools, "Edge ID");
        edgeIdInput_ = createControl<wxTextCtrl>(*spanningPanel_, wxID_ANY);
        tools->Add(edgeIdInput_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addLabel(*spanningPanel_, *tools, "New weight");
        edgeWeightInput_ = createControl<wxTextCtrl>(*spanningPanel_, wxID_ANY);
        tools->Add(edgeWeightInput_.get(), 0, wxEXPAND | wxTOP | wxBOTTOM, 6);
        addButton(*spanningPanel_, *tools, "Set edge weight", [this] {
            auto id = parseNumber<EdgeId>(edgeIdInput_->GetValue(), "edge ID");
            auto weight = parseNumber<double>(edgeWeightInput_->GetValue(), "weight");
            if (!id) {
                showError(id.error());
                return;
            }
            if (!weight) {
                showError(weight.error());
                return;
            }
            auto changed = spanningApplication_.setWeight(*id, *weight);
            if (!changed)
                showError(changed.error());
            else
                refresh();
        });
        tools->AddSpacer(12);
        addButton(*spanningPanel_, *tools, "Run Kruskal", [this] {
            runBackgroundTask([this] {
                return spanningApplication_.computeForest();
            });
        });
        addButton(*spanningPanel_, *tools, "Export forest CSV...", [this] {
            wxFileDialog dialog(this,
                "Export weighted graph and forest",
                "",
                "forest.csv",
                "CSV files (*.csv)|*.csv",
                wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (dialog.ShowModal() != wxID_OK)
                return;
            const auto path = std::filesystem::path(convertToUtf8(dialog.GetPath()));
            runBackgroundTask([this, path] {
                return spanningApplication_.exportEdgesCsv(path);
            });
        });
        auto note = createControl<wxStaticText>(*spanningPanel_,
            wxID_ANY,
            R"(Edit or generate the structure on Graph,
then copy it here and assign weights.
Click an edge row to edit its weight.

Green edges form the minimum forest.
Negative and zero weights are allowed.
Disconnected graphs produce a forest.

Changes on Graph do not change
this weighted graph. Copying replaces
all its weights.
File / Save stores the Graph tab;
use CSV to export weights and result.)");
        tools->Add(note.get(), 0, wxTOP, 10);
        addSizer(*root, std::move(tools), 0, wxEXPAND | wxALL, 12);
        auto view = std::make_unique<wxBoxSizer>(wxVERTICAL);
        spanningSummary_ = createControl<wxStaticText>(*spanningPanel_, wxID_ANY, "");
        view->Add(spanningSummary_.get(), 0, wxBOTTOM, 8);
        spanningCanvas_ = createControl<GraphCanvas>(*spanningPanel_, spanningApplication_, busy_);
        view->Add(spanningCanvas_.get(), 3, wxEXPAND | wxBOTTOM, 8);
        spanningTable_ =
            createControl<WeightedEdgeTable>(*spanningPanel_, spanningApplication_, busy_);
        view->Add(spanningTable_.get(), 2, wxEXPAND);
        spanningTable_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event) {
            if (busy_)
                return;
            edgeIdInput_->SetValue(spanningTable_->GetItemText(event.GetIndex(), 0));
            const auto id = parseNumber<EdgeId>(edgeIdInput_->GetValue(), "edge ID");
            if (id)
                edgeWeightInput_->SetValue(convertToWxString(
                    std::format("{}", spanningApplication_.graph().weight(*id)->get())));
        });
        addSizer(*root, std::move(view), 1, wxEXPAND | wxALL, 12);
        spanningPanel_->SetSizer(root.release());
        notebook.AddPage(spanningPanel_.get(), "Minimum spanning forest");
    }

public:
    MainFrame()
        : wxFrame(
              nullptr, wxID_ANY, "DOR3 — Graph algorithms", wxDefaultPosition, wxSize(1200, 850)) {
        SetMinSize(wxSize(1040, 820));
        auto menuBar = std::make_unique<wxMenuBar>();
        auto file = std::make_unique<wxMenu>();
        file->Append(wxID_NEW, "&New\tCtrl+N");
        file->Append(wxID_OPEN, "&Open...\tCtrl+O");
        file->Append(wxID_SAVE, "&Save\tCtrl+S");
        file->Append(wxID_SAVEAS, "Save &as...\tCtrl+Shift+S");
        file->AppendSeparator();
        file->Append(wxID_EXIT, "E&xit\tCtrl+Q");
        menuBar->Append(file.get(), "&File");
        file.release(); // NOLINT(bugprone-unused-return-value,cert-err33-c)
        SetMenuBar(menuBar.release());
        CreateStatusBar();
        notebook_ = createControl<wxNotebook>(*this, wxID_ANY);
        buildGraphPage(*notebook_);
        buildComparisonPage(*notebook_);
        buildSpanningPage(*notebook_);
        auto sizer = std::make_unique<wxBoxSizer>(wxVERTICAL);
        sizer->Add(notebook_.get(), 1, wxEXPAND);
        SetSizer(sizer.release());
        Bind(
            wxEVT_MENU,
            [this](wxCommandEvent&) {
                executeWithErrorHandling([this] {
                    if (confirmReplacement()) {
                        graphApplication_.clear();
                        currentPath_.clear();
                        vertexIdInput_->Clear();
                        refresh();
                    }
                });
            },
            wxID_NEW);
        Bind(
            wxEVT_MENU,
            [this](wxCommandEvent&) {
                executeWithErrorHandling([this] {
                    open();
                });
            },
            wxID_OPEN);
        Bind(
            wxEVT_MENU,
            [this](wxCommandEvent&) {
                executeWithErrorHandling([this] {
                    (void)save(false);
                });
            },
            wxID_SAVE);
        Bind(
            wxEVT_MENU,
            [this](wxCommandEvent&) {
                executeWithErrorHandling([this] {
                    (void)save(true);
                });
            },
            wxID_SAVEAS);
        Bind(
            wxEVT_MENU,
            [this](wxCommandEvent&) {
                Close();
            },
            wxID_EXIT);
        Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& event) {
            if (busy_) {
                if (event.CanVeto()) {
                    closeRequested_ = true;
                    event.Veto();
                    SetStatusText("Closing after the current operation finishes...");
                } else {
                    worker_.join();
                    event.Skip();
                }
                return;
            }
            if (event.CanVeto() && graphApplication_.isModified()) {
                const auto answer = wxMessageBox("Save graph changes before closing?",
                    "DOR3",
                    wxYES_NO | wxCANCEL | wxICON_QUESTION,
                    this);
                if (answer == wxCANCEL) {
                    event.Veto();
                    return;
                }
                if (answer == wxYES) {
                    bool saved = false;
                    executeWithErrorHandling([&] {
                        saved = save(false);
                    });
                    if (!saved) {
                        event.Veto();
                        return;
                    }
                }
            }
            event.Skip();
        });
        refresh();
        Centre();
    }
};

class Dor3App final : public wxApp {
    bool OnInit() override {
        try {
            auto frame = std::make_unique<MainFrame>();
            SetTopWindow(frame.get());
            frame->Show();
            frame.release(); // NOLINT(bugprone-unused-return-value,cert-err33-c)
            return true;
        } catch (const std::exception& error) {
            wxMessageBox(
                convertToWxString(error.what()), "DOR3 startup error", wxOK | wxICON_ERROR);
            return false;
        }
    }
};

wxIMPLEMENT_APP(Dor3App);
