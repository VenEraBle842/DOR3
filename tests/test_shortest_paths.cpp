#include <shortest_paths.hpp>
#include <gtest/gtest.h>
#include <algorithm>
#include <memory>
#include <limits>
#include <random>

static_assert(DijkstraWeight<int>);
static_assert(DijkstraWeight<unsigned long long>);
static_assert(DijkstraWeight<double>);
static_assert(!DijkstraWeight<bool>);
static_assert(!DijkstraWeight<std::string>);

TEST(ShortestPaths, FindsDistancesAndPredecessorsWithoutChangingGraph) {
    WeightedUndirectedGraph<int, int> graph;
    for (int i = 0; i < 5; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(0, 1, 9));
    const auto first = graph.addEdge(0, 2, 2);
    ASSERT_TRUE(first);
    const auto second = graph.addEdge(2, 1, 3);
    ASSERT_TRUE(second);
    const auto third = graph.addEdge(1, 3, 1);
    ASSERT_TRUE(third);
    ASSERT_TRUE(graph.addEdge(2, 3, 8));
    auto paths = findShortestPaths(graph, 0);
    ASSERT_TRUE(paths);
    EXPECT_EQ(paths->sourceVertexId, 0);
    EXPECT_EQ(*paths->distance(0), 0);
    EXPECT_EQ(*paths->distance(1), 5);
    EXPECT_EQ(*paths->distance(2), 2);
    EXPECT_EQ(*paths->distance(3), 6);
    EXPECT_FALSE(*paths->distance(4));
    EXPECT_FALSE(paths->predecessorVertexIds[0]);
    EXPECT_FALSE(paths->predecessorEdgeIds[4]);
    EXPECT_EQ(paths->predecessorVertexIds[1], 2);
    EXPECT_EQ(paths->predecessorEdgeIds[1], *second);
    EXPECT_EQ(paths->predecessorEdgeIds[2], *first);
    EXPECT_EQ(paths->predecessorEdgeIds[3], *third);
    auto missing = paths->distance(9);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, GraphErrorCode::InvalidVertex);
    EXPECT_EQ(graph.edgeCount(), 5);
    EXPECT_EQ(graph.weight(0)->get(), 9);
}

TEST(ShortestPaths, HandlesMissingSourceEmptyAndIsolatedGraphs) {
    WeightedUndirectedGraph<int, unsigned> graph;
    auto empty = findShortestPaths(graph, 0);
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code, GraphErrorCode::InvalidVertex);
    ASSERT_TRUE(graph.addVertexWithId(70, 1));
    auto paths = findShortestPaths(graph, 70);
    ASSERT_TRUE(paths);
    ASSERT_EQ(paths->vertexIds.size(), 1);
    EXPECT_EQ(*paths->distance(70), 0u);
    EXPECT_FALSE(paths->predecessorVertexIds[0]);
    EXPECT_FALSE(findShortestPaths(graph, 0));
}

TEST(ShortestPaths, StableIdsZeroCyclesAndEqualDistancesAreDeterministic) {
    WeightedUndirectedGraph<int, double> graph;
    for (const auto id : {4u, 10u, 30u, 80u, 100u})
        ASSERT_TRUE(graph.addVertexWithId(id, 0));
    ASSERT_TRUE(graph.removeVertex(10));
    ASSERT_TRUE(graph.addEdgeWithId(12, 100, 80, 1));
    ASSERT_TRUE(graph.addEdgeWithId(40, 100, 30, 1));
    ASSERT_TRUE(graph.addEdgeWithId(90, 30, 4, 0));
    ASSERT_TRUE(graph.addEdgeWithId(120, 80, 4, 0));
    ASSERT_TRUE(graph.addEdgeWithId(150, 30, 80, 0));
    auto paths = findShortestPaths(graph, 100);
    ASSERT_TRUE(paths);
    EXPECT_EQ(*paths->distance(4), 1);
    EXPECT_EQ(paths->predecessorVertexIds[0], 30);
    EXPECT_EQ(paths->predecessorEdgeIds[0], 90);
    ASSERT_TRUE(graph.setWeight(90, 5));
    auto updated = findShortestPaths(graph, 100);
    ASSERT_TRUE(updated);
    EXPECT_EQ(updated->predecessorVertexIds[0], 80);
    EXPECT_EQ(paths->predecessorVertexIds[0], 30);
    ASSERT_TRUE(graph.removeEdge(120));
    auto removed = findShortestPaths(graph, 100);
    ASSERT_TRUE(removed);
    EXPECT_EQ(*removed->distance(4), 6);
}

TEST(ShortestPaths, RejectsNegativeAndNonFiniteWeightsEvenInAnotherComponent) {
    WeightedUndirectedGraph<int, double> graph;
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(1, 2, 1));
    for (const auto weight : {-1.0, std::numeric_limits<double>::infinity(),
             -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        ASSERT_TRUE(graph.setWeight(0, weight));
        auto paths = findShortestPaths(graph, 0);
        ASSERT_FALSE(paths);
        EXPECT_EQ(paths.error().code, GraphErrorCode::InvalidDijkstraWeight);
    }
    WeightedUndirectedGraph<int, int> signedGraph;
    ASSERT_TRUE(signedGraph.addVertex(0));
    ASSERT_TRUE(signedGraph.addVertex(1));
    ASSERT_TRUE(signedGraph.addEdge(0, 1, -1));
    EXPECT_FALSE(findShortestPaths(signedGraph, 0));
}

template <DijkstraWeight TWeight>
void expectDistanceRangeHandling() {
    WeightedUndirectedGraph<int, TWeight> graph;
    for (int i = 0; i < 4; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    const auto maximum = std::numeric_limits<TWeight>::max();
    ASSERT_TRUE(graph.addEdge(0, 1, maximum));
    ASSERT_TRUE(graph.addEdge(1, 2, maximum));
    auto overflow = findShortestPaths(graph, 0);
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error().code, GraphErrorCode::DistanceOverflow);
    ASSERT_TRUE(graph.addEdge(0, 3, maximum));
    ASSERT_TRUE(graph.addEdge(3, 2, TWeight{}));
    auto alternative = findShortestPaths(graph, 0);
    ASSERT_TRUE(alternative);
    EXPECT_EQ(*alternative->distance(1), maximum);
    EXPECT_EQ(*alternative->distance(2), maximum);
    ASSERT_TRUE(graph.setWeight(0, TWeight{1}));
    ASSERT_TRUE(graph.setWeight(1, TWeight{1}));
    auto shorter = findShortestPaths(graph, 0);
    ASSERT_TRUE(shorter);
    EXPECT_EQ(*shorter->distance(2), TWeight{2});
}

TEST(ShortestPaths, HandlesOverflowAndMaximumFiniteDistance) {
    expectDistanceRangeHandling<int>();
    expectDistanceRangeHandling<unsigned long long>();
    expectDistanceRangeHandling<double>();
}

TEST(ShortestPaths, MatchesFloydWarshallAndPredecessorPathsOnRandomGraphs) {
    std::mt19937 random(482);
    constexpr std::size_t count = 6;
    for (int trial = 0; trial < 50; ++trial) {
        WeightedUndirectedGraph<int, int> graph;
        int distances[count][count];
        for (std::size_t i = 0; i < count; ++i) {
            ASSERT_TRUE(graph.addVertexWithId(i * 7 + 3, 0));
            for (std::size_t j = 0; j < count; ++j)
                distances[i][j] = i == j ? 0 : 10000;
        }
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t j = i + 1; j < count; ++j) {
                if (random() % 3) {
                    const int weight = static_cast<int>(random() % 10);
                    ASSERT_TRUE(graph.addEdge(i * 7 + 3, j * 7 + 3, weight));
                    distances[i][j] = distances[j][i] = weight;
                }
            }
        }
        for (std::size_t k = 0; k < count; ++k)
            for (std::size_t i = 0; i < count; ++i)
                for (std::size_t j = 0; j < count; ++j)
                    distances[i][j] = std::min(distances[i][j], distances[i][k] + distances[k][j]);
        for (std::size_t source = 0; source < count; ++source) {
            auto paths = findShortestPaths(graph, source * 7 + 3);
            ASSERT_TRUE(paths);
            for (std::size_t target = 0; target < count; ++target) {
                if (distances[source][target] == 10000) {
                    EXPECT_FALSE(paths->distances[target]);
                    continue;
                }
                EXPECT_EQ(paths->distances[target], distances[source][target]);
                auto current = target;
                int total = 0;
                std::size_t steps = 0;
                while (current != source) {
                    ASSERT_LT(steps++, count);
                    ASSERT_TRUE(paths->predecessorEdgeIds[current]);
                    ASSERT_TRUE(paths->predecessorVertexIds[current]);
                    const auto edgeId = *paths->predecessorEdgeIds[current];
                    const auto parent = *paths->predecessorVertexIds[current];
                    const auto& edge = graph.edge(edgeId)->get();
                    EXPECT_TRUE((edge.firstVertexId == parent && edge.secondVertexId == paths->vertexIds[current]) ||
                        (edge.secondVertexId == parent && edge.firstVertexId == paths->vertexIds[current]));
                    total += graph.weight(edgeId)->get();
                    current = *findVertexPositionById(paths->vertexIds, parent);
                }
                EXPECT_EQ(total, distances[source][target]);
            }
        }
    }
}

TEST(ShortestPaths, SupportsMoveOnlyVertexData) {
    WeightedUndirectedGraph<std::unique_ptr<int>, unsigned> graph;
    ASSERT_TRUE(graph.addVertex(std::make_unique<int>(7)));
    ASSERT_TRUE(graph.addVertex(std::make_unique<int>(8)));
    ASSERT_TRUE(graph.addEdge(0, 1, 4));
    auto paths = findShortestPaths(graph, 1);
    ASSERT_TRUE(paths);
    EXPECT_EQ(*paths->distance(0), 4u);
    EXPECT_EQ(*graph.vertex(0)->get().data, 7);
}
