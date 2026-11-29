#pragma once

#include "spanning_forest.hpp"
#include <filesystem>
#include <optional>

using WeightedGraph = WeightedUndirectedGraph<VertexData, double>;

struct SpanningForestComputation {
    SpanningForestResult forest;
    long double totalWeight = 0;
    double elapsedMicroseconds = 0;
};

class SpanningForestApplication {
    WeightedGraph graph_;
    std::optional<SpanningForestComputation> computation_;

public:
    const WeightedGraph& graph() const noexcept {
        return graph_;
    }

    const std::optional<SpanningForestComputation>& computation() const noexcept {
        return computation_;
    }

    Result<void> copyGraphWithInitialWeight(const Graph& source, double initialWeight);
    Result<void> setWeight(EdgeId id, double weight);
    Result<void> computeForest();
    Result<void> exportEdgesCsv(const std::filesystem::path& path) const;
};
