#pragma once

#include "graph.hpp"
#include "disjoint_set.hpp"
#include "sequence/sequence_heap_sort.hpp"
#include <cmath>
#include <functional>

struct SpanningForestResult {
    ArraySequence<VertexId> vertexIds;
    ArraySequence<EdgeId> edgeIds;
    std::size_t componentCount = 0;
};

struct EdgePositions {
    EdgeId id;
    std::size_t firstPosition, secondPosition;
};

template <VertexDataType TData, class TWeight, class Compare>
    requires std::strict_weak_order<Compare, const TWeight&, const TWeight&>
bool compareSpanningEdges(const WeightedUndirectedGraph<TData, TWeight>& graph,
    const EdgePositions& first,
    const EdgePositions& second,
    Compare& compare) {
    const auto& left = graph.weight(first.id)->get();
    const auto& right = graph.weight(second.id)->get();
    if (compare(left, right))
        return true;
    if (compare(right, left))
        return false;
    return first.id < second.id;
}

template <VertexDataType TData, class TWeight, class Compare>
    requires std::strict_weak_order<Compare, const TWeight&, const TWeight&>
Result<ArraySequence<EdgePositions>> prepareSpanningEdges(
    const WeightedUndirectedGraph<TData, TWeight>& graph,
    const ArraySequence<VertexId>& vertexIds,
    Compare compare) {
    const auto graphVertexIds = graph.vertexIds();
    if (vertexIds.size() != graphVertexIds.size()) {
        return failure(GraphErrorCode::InvalidParameters, "Vertex IDs must match the graph.");
    }
    for (std::size_t i = 0; i < graphVertexIds.size(); ++i) {
        if (vertexIds[i] != graphVertexIds[i]) {
            return failure(GraphErrorCode::InvalidParameters,
                "Vertex IDs must match the graph in ascending order.");
        }
    }
    ArraySequence<EdgePositions> edges;
    auto reserved = edges.reserve(graph.edgeCount());
    if (!reserved)
        return failure(reserved.error());
    for (const auto id : graph.edgeIds()) {
        const auto& edge = graph.edge(id)->get();
        if constexpr (std::floating_point<TWeight>) {
            if (!std::isfinite(graph.weight(id)->get())) {
                return failure(GraphErrorCode::InvalidWeight, "Edge " + std::to_string(id));
            }
        }
        edges
            .push_back({id,
                *findVertexPositionById(vertexIds, edge.firstVertexId),
                *findVertexPositionById(vertexIds, edge.secondVertexId)})
            .value();
    }
    heapSort(edges, [&](const EdgePositions& first, const EdgePositions& second) {
        return compareSpanningEdges(graph, first, second, compare);
    });
    return edges;
}

template <VertexDataType TData, class TWeight, class Compare = std::less<TWeight>>
    requires std::strict_weak_order<Compare, const TWeight&, const TWeight&>
Result<SpanningForestResult> findMinimumSpanningForest(
    const WeightedUndirectedGraph<TData, TWeight>& graph, Compare compare = {}) {
    SpanningForestResult result;
    result.vertexIds = graph.vertexIds();
    auto edges = prepareSpanningEdges(graph, result.vertexIds, compare);
    if (!edges)
        return std::unexpected(edges.error());
    auto reserved = result.edgeIds.reserve(graph.vertexCount() ? graph.vertexCount() - 1 : 0);
    if (!reserved)
        return failure(reserved.error());
    DisjointSet components(graph.vertexCount());
    for (const auto& edge : *edges) {
        if (components.unite(edge.firstPosition, edge.secondPosition)) {
            result.edgeIds.push_back(edge.id).value();
        }
    }
    result.componentCount = components.componentCount();
    return result;
}

template <VertexDataType TData, class TWeight, class Compare = std::less<TWeight>>
    requires std::strict_weak_order<Compare, const TWeight&, const TWeight&>
Result<void> validateMinimumSpanningForest(const WeightedUndirectedGraph<TData, TWeight>& graph,
    const SpanningForestResult& result,
    Compare compare = {}) {
    const auto ids = graph.vertexIds();
    if (result.vertexIds.size() != ids.size() || result.componentCount > ids.size() ||
        result.edgeIds.size() != ids.size() - result.componentCount) {
        return failure(GraphErrorCode::InvalidSpanningForest, "Different vertex count.");
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (result.vertexIds[i] != ids[i]) {
            return failure(GraphErrorCode::InvalidSpanningForest, "Different vertex IDs.");
        }
    }
    DisjointSet selectedComponents(ids.size());
    ArraySequence<EdgePositions> selected;
    auto reserved = selected.reserve(result.edgeIds.size());
    if (!reserved)
        return failure(reserved.error());
    for (const auto id : result.edgeIds) {
        auto edge = graph.edge(id);
        if (!edge)
            return failure(GraphErrorCode::InvalidSpanningForest, "Unknown edge.");
        const auto first = *findVertexPositionById(ids, edge->get().firstVertexId);
        const auto second = *findVertexPositionById(ids, edge->get().secondVertexId);
        if (!selectedComponents.unite(first, second)) {
            return failure(GraphErrorCode::InvalidSpanningForest, "Cycle or repeated edge.");
        }
        selected.push_back({id, first, second}).value();
    }
    if (result.componentCount != selectedComponents.componentCount()) {
        return failure(GraphErrorCode::InvalidSpanningForest, "Incorrect component count.");
    }
    auto edges = prepareSpanningEdges(graph, ids, compare);
    if (!edges)
        return std::unexpected(edges.error());
    heapSort(selected, [&](const EdgePositions& first, const EdgePositions& second) {
        return compareSpanningEdges(graph, first, second, compare);
    });
    // Для каждого исходного ребра должен существовать путь из выбранных ребер
    // с весами не больше его веса; это проверяет покрытие компонент и минимальность
    DisjointSet prefixComponents(ids.size());
    std::size_t position = 0;
    for (const auto& edge : *edges) {
        while (position < selected.size() &&
            !compare(graph.weight(edge.id)->get(), graph.weight(selected[position].id)->get())) {
            prefixComponents.unite(
                selected[position].firstPosition, selected[position].secondPosition);
            ++position;
        }
        if (prefixComponents.representative(edge.firstPosition) !=
            prefixComponents.representative(edge.secondPosition)) {
            return failure(
                GraphErrorCode::InvalidSpanningForest, "Missing connection or non-minimal forest.");
        }
    }
    return {};
}
