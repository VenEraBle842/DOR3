#pragma once

#include "graph.hpp"
#include <cmath>
#include <limits>
#include <optional>

template <class T>
concept DijkstraWeight = (std::integral<T> || std::floating_point<T>) && !std::same_as<T, bool>;

template <DijkstraWeight TWeight>
struct ShortestPathsResult {
    VertexId sourceVertexId{};
    ArraySequence<VertexId> vertexIds;
    ArraySequence<std::optional<TWeight>> distances;
    ArraySequence<std::optional<VertexId>> predecessorVertexIds;
    ArraySequence<std::optional<EdgeId>> predecessorEdgeIds;

    Result<std::optional<TWeight>> distance(VertexId id) const {
        const auto position = findVertexPositionById(vertexIds, id);
        if (!position)
            return failure(GraphErrorCode::InvalidVertex);
        return distances[*position];
    }
};

template <VertexDataType TData, DijkstraWeight TWeight>
Result<ShortestPathsResult<TWeight>> findShortestPaths(
    const WeightedUndirectedGraph<TData, TWeight>& graph, VertexId sourceVertexId) {
    if (!graph.containsVertex(sourceVertexId))
        return failure(GraphErrorCode::InvalidVertex);
    for (const auto id : graph.edgeIds()) {
        const auto weight = graph.weight(id)->get();
        if constexpr (std::floating_point<TWeight>) {
            if (!std::isfinite(weight))
                return failure(GraphErrorCode::InvalidDijkstraWeight, "Edge " + std::to_string(id));
        }
        if (weight < TWeight{})
            return failure(GraphErrorCode::InvalidDijkstraWeight, "Edge " + std::to_string(id));
    }

    ShortestPathsResult<TWeight> result;
    result.sourceVertexId = sourceVertexId;
    result.vertexIds = graph.vertexIds();
    const auto count = result.vertexIds.size();
    result.distances = ArraySequence<std::optional<TWeight>>(count);
    result.predecessorVertexIds = ArraySequence<std::optional<VertexId>>(count);
    result.predecessorEdgeIds = ArraySequence<std::optional<EdgeId>>(count);
    ArraySequence<bool> visited(count, false), overflowed(count, false);
    result.distances[*findVertexPositionById(result.vertexIds, sourceVertexId)] = TWeight{};

    for (std::size_t step = 0; step < count; ++step) {
        std::optional<std::size_t> nearest;
        for (std::size_t i = 0; i < count; ++i) {
            if (!visited[i] && result.distances[i] &&
                (!nearest || *result.distances[i] < *result.distances[*nearest])) {
                nearest = i;
            }
        }
        if (!nearest)
            break;
        const auto current = *nearest;
        visited[current] = true;
        const auto currentDistance = *result.distances[current];
        for (const auto& adjacent : graph.neighbors(result.vertexIds[current])->get()) {
            const auto next = *findVertexPositionById(result.vertexIds, adjacent.neighborId);
            if (visited[next])
                continue;
            const auto weight = graph.weight(adjacent.edgeId)->get();
            if constexpr (std::integral<TWeight>) {
                if (weight > std::numeric_limits<TWeight>::max() - currentDistance) {
                    overflowed[next] = true;
                    continue;
                }
            }
            const auto candidate = static_cast<TWeight>(currentDistance + weight);
            if constexpr (std::floating_point<TWeight>) {
                if (!std::isfinite(candidate)) {
                    overflowed[next] = true;
                    continue;
                }
            }
            if (!result.distances[next] || candidate < *result.distances[next]) {
                result.distances[next] = candidate;
                result.predecessorVertexIds[next] = result.vertexIds[current];
                result.predecessorEdgeIds[next] = adjacent.edgeId;
            }
        }
    }
    // Переполнение длинного обходного пути не мешает более короткому пути
    // Отказ нужен лишь для достижимой вершины без представимого расстояния
    for (std::size_t i = 0; i < count; ++i) {
        if (overflowed[i] && !result.distances[i])
            return failure(GraphErrorCode::DistanceOverflow,
                "Vertex " + std::to_string(result.vertexIds[i]));
    }
    return result;
}
