#include <spanning_forest_application.hpp>
#include <application_limits.hpp>
#include <storage.hpp>
#include <chrono>
#include <iomanip>
#include <limits>
#include <locale>
#include <ostream>

Result<void> SpanningForestApplication::copyGraphWithInitialWeight(
    const Graph& source, double initialWeight) {
    if (!std::isfinite(initialWeight))
        return failure(GraphErrorCode::InvalidWeight);
    auto sizeValidation = validateGraphLimits(source.vertexCount(), source.edgeCount());
    if (!sizeValidation)
        return sizeValidation;
    WeightedGraph replacement;
    for (const auto id : source.vertexIds()) {
        auto added = replacement.addVertexWithId(id, source.vertex(id)->get().data);
        if (!added)
            return std::unexpected(added.error());
    }
    for (const auto id : source.edgeIds()) {
        const auto& edge = source.edge(id)->get();
        auto added =
            replacement.addEdgeWithId(id, edge.firstVertexId, edge.secondVertexId, initialWeight);
        if (!added)
            return std::unexpected(added.error());
    }
    auto advanced = replacement.advanceIdCounters(source.vertexIdCounter(), source.edgeIdCounter());
    if (!advanced)
        return advanced;
    graph_ = std::move(replacement);
    computation_.reset();
    return {};
}

Result<void> SpanningForestApplication::setWeight(EdgeId id, double weight) {
    if (!std::isfinite(weight))
        return failure(GraphErrorCode::InvalidWeight);
    auto changed = graph_.setWeight(id, weight);
    if (changed)
        computation_.reset();
    return changed;
}

Result<void> SpanningForestApplication::computeForest() {
    const auto start = std::chrono::steady_clock::now();
    auto forest = findMinimumSpanningForest(graph_);
    const auto stop = std::chrono::steady_clock::now();
    if (!forest)
        return std::unexpected(forest.error());
    auto checked = validateMinimumSpanningForest(graph_, *forest);
    if (!checked)
        return checked;
    long double total = 0;
    for (const auto id : forest->edgeIds) {
        total += static_cast<long double>(graph_.weight(id)->get());
        if (!std::isfinite(total)) {
            return failure(
                GraphErrorCode::InvalidParameters, "Total weight exceeds the numeric range.");
        }
    }
    computation_ = SpanningForestComputation{
        std::move(*forest), total, std::chrono::duration<double, std::micro>(stop - start).count()};
    return {};
}

Result<void> SpanningForestApplication::exportEdgesCsv(const std::filesystem::path& path) const {
    if (!computation_)
        return failure(GraphErrorCode::InvalidParameters, "Compute the forest before exporting.");
    // Отметки в порядке ID позволяют экспортировать каждое ребро один раз
    auto selected = computation_->forest.edgeIds;
    heapSort(selected);
    return writeFile(path, [&](std::ostream& output) -> Result<void> {
        output.imbue(std::locale::classic());
        output << "Edge,FirstVertex,SecondVertex,Weight,Selected\n";
        output << std::setprecision(std::numeric_limits<double>::max_digits10);
        std::size_t position = 0;
        for (const auto id : graph_.edgeIds()) {
            while (position < selected.size() && selected[position] < id)
                ++position;
            const auto& edge = graph_.edge(id)->get();
            output << id << ',' << edge.firstVertexId << ',' << edge.secondVertexId << ','
                   << graph_.weight(id)->get() << ','
                   << (position < selected.size() && selected[position] == id ? "true" : "false")
                   << '\n';
        }
        if (!output)
            return failure(GraphErrorCode::FileWrite);
        return {};
    });
}
