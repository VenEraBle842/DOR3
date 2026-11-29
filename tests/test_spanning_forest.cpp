#include <spanning_forest_application.hpp>
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <random>

TEST(DisjointSet, MergesComponentsAndCompressesPaths) {
    DisjointSet sets(6);
    EXPECT_EQ(sets.componentCount(), 6);
    EXPECT_TRUE(sets.unite(0, 1));
    EXPECT_TRUE(sets.unite(2, 3));
    EXPECT_TRUE(sets.unite(1, 3));
    EXPECT_FALSE(sets.unite(0, 2));
    EXPECT_EQ(sets.representative(0), sets.representative(3));
    EXPECT_NE(sets.representative(0), sets.representative(4));
    EXPECT_EQ(sets.componentCount(), 3);
}

TEST(SpanningForest, PreparationRequiresTheExactSortedVertexIdsIncludingIsolatedVertices) {
    WeightedUndirectedGraph<int, int> graph;
    for (const VertexId id : {4u, 100u, 700u, 900u})
        ASSERT_TRUE(graph.addVertexWithId(id, 0));
    ASSERT_TRUE(graph.addEdge(4, 100, 2));
    ASSERT_TRUE(graph.addEdge(100, 700, 1));

    const ArraySequence<VertexId> invalidLists[] = {
        {},
        {4, 100, 700},
        {4, 100, 900},
        {4, 100, 700, 901},
        {4, 100, 700, 700},
        {100, 4, 700, 900},
        {4, 100, 700, 900, 1000}};
    std::size_t caseIndex = 0;
    for (const auto& ids : invalidLists) {
        SCOPED_TRACE(caseIndex++);
        auto prepared = prepareSpanningEdges(graph, ids, std::less<int>{});
        ASSERT_FALSE(prepared);
        EXPECT_EQ(prepared.error().code, GraphErrorCode::InvalidParameters);
    }
    EXPECT_EQ(graph.vertexCount(), 4);
    EXPECT_EQ(graph.edgeCount(), 2);
    EXPECT_EQ(graph.weight(0)->get(), 2);
    EXPECT_EQ(graph.weight(1)->get(), 1);

    auto prepared = prepareSpanningEdges(graph, graph.vertexIds(), std::less<int>{});
    ASSERT_TRUE(prepared);
    ASSERT_EQ(prepared->size(), 2);
    EXPECT_EQ((*prepared)[0].id, 1);
    EXPECT_EQ((*prepared)[0].firstPosition, 1);
    EXPECT_EQ((*prepared)[0].secondPosition, 2);
    EXPECT_EQ((*prepared)[1].id, 0);

    WeightedUndirectedGraph<int, int> empty;
    auto emptyEdges = prepareSpanningEdges(empty, {}, std::less<int>{});
    ASSERT_TRUE(emptyEdges);
    EXPECT_TRUE(emptyEdges->empty());
}

TEST(SpanningForest, CustomWeightOrderAndEqualWeightTieBreakingAgreeWithValidation) {
    WeightedUndirectedGraph<int, int> graph;
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(0, 1, 1));
    ASSERT_TRUE(graph.addEdge(1, 2, 3));
    ASSERT_TRUE(graph.addEdge(0, 2, 3));

    auto forest = findMinimumSpanningForest(graph, std::greater<int>{});
    ASSERT_TRUE(forest);
    ASSERT_EQ(forest->edgeIds.size(), 2);
    EXPECT_EQ(forest->edgeIds[0], 1);
    EXPECT_EQ(forest->edgeIds[1], 2);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *forest, std::greater<int>{}));
    EXPECT_FALSE(validateMinimumSpanningForest(graph, *forest));
}

TEST(SpanningForest, EmptyIsolatedAndDisconnectedGraphs) {
    WeightedUndirectedGraph<int, int> graph;
    auto empty = findMinimumSpanningForest(graph);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->componentCount, 0);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *empty));
    for (int i = 0; i < 6; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    auto isolated = findMinimumSpanningForest(graph);
    EXPECT_EQ(isolated->componentCount, 6);
    ASSERT_TRUE(graph.addEdge(0, 1, -3));
    ASSERT_TRUE(graph.addEdge(1, 2, 0));
    ASSERT_TRUE(graph.addEdge(0, 2, 8));
    ASSERT_TRUE(graph.addEdge(3, 4, -1));
    auto forest = findMinimumSpanningForest(graph);
    ASSERT_TRUE(forest);
    EXPECT_EQ(forest->componentCount, 3);
    EXPECT_EQ(forest->edgeIds.size(), 3);
    int total = 0;
    for (const auto id : forest->edgeIds)
        total += graph.weight(id)->get();
    EXPECT_EQ(total, -4);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *forest));
    EXPECT_EQ(graph.edgeCount(), 4);
}

TEST(SpanningForest, StableIdsAfterDeletionAndWeightChanges) {
    WeightedUndirectedGraph<int, double> graph;
    ASSERT_TRUE(graph.addVertexWithId(4, 0));
    ASSERT_TRUE(graph.addVertexWithId(100, 1));
    ASSERT_TRUE(graph.addVertexWithId(700, 2));
    ASSERT_TRUE(graph.addVertexWithId(900, 3));
    ASSERT_TRUE(graph.addEdgeWithId(5, 4, 100, 4));
    ASSERT_TRUE(graph.addEdgeWithId(20, 100, 700, 2));
    ASSERT_TRUE(graph.addEdgeWithId(90, 4, 700, 3));
    ASSERT_TRUE(graph.removeVertex(900));
    ASSERT_TRUE(graph.removeEdge(5));
    auto forest = findMinimumSpanningForest(graph);
    ASSERT_TRUE(forest);
    EXPECT_EQ(forest->componentCount, 1);
    ASSERT_EQ(forest->edgeIds.size(), 2);
    EXPECT_EQ(forest->edgeIds[0], 20);
    EXPECT_EQ(forest->edgeIds[1], 90);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *forest));
    ASSERT_TRUE(graph.setWeight(90, -9));
    forest = findMinimumSpanningForest(graph);
    EXPECT_EQ(forest->edgeIds[0], 90);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *forest));
}

TEST(SpanningForest, EqualWeightsUseEdgeIdAndRejectNonFiniteWeights) {
    WeightedUndirectedGraph<int, double> graph;
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(0, 1, 1));
    ASSERT_TRUE(graph.addEdge(1, 2, 1));
    ASSERT_TRUE(graph.addEdge(2, 0, 1));
    auto forest = findMinimumSpanningForest(graph);
    ASSERT_TRUE(forest);
    EXPECT_EQ(forest->edgeIds[0], 0);
    EXPECT_EQ(forest->edgeIds[1], 1);
    auto alternative = *forest;
    alternative.edgeIds = {1, 2};
    EXPECT_TRUE(validateMinimumSpanningForest(graph, alternative));
    for (const auto weight : {std::numeric_limits<double>::infinity(),
             -std::numeric_limits<double>::infinity(),
             std::numeric_limits<double>::quiet_NaN()}) {
        ASSERT_TRUE(graph.setWeight(2, weight));
        auto result = findMinimumSpanningForest(graph);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, GraphErrorCode::InvalidWeight);
        EXPECT_FALSE(validateMinimumSpanningForest(graph, *forest));
    }
}

struct OrderedMoveOnlyWeight {
    int priority;

    explicit OrderedMoveOnlyWeight(int value) : priority(value) {}

    OrderedMoveOnlyWeight(OrderedMoveOnlyWeight&&) = default;
    OrderedMoveOnlyWeight& operator=(OrderedMoveOnlyWeight&&) = default;
};

TEST(SpanningForest, SupportsMoveOnlyWeightsWithoutArithmeticOrDefaultConstructor) {
    WeightedUndirectedGraph<int, OrderedMoveOnlyWeight> graph;
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(0, 1, OrderedMoveOnlyWeight(3)));
    ASSERT_TRUE(graph.addEdge(1, 2, OrderedMoveOnlyWeight(1)));
    ASSERT_TRUE(graph.addEdge(0, 2, OrderedMoveOnlyWeight(2)));
    const auto compare = [](const auto& first, const auto& second) {
        return first.priority < second.priority;
    };
    auto forest = findMinimumSpanningForest(graph, compare);
    ASSERT_TRUE(forest);
    EXPECT_EQ(forest->edgeIds[0], 1);
    EXPECT_EQ(forest->edgeIds[1], 2);
    EXPECT_TRUE(validateMinimumSpanningForest(graph, *forest, compare));
}

TEST(SpanningForest, ValidatorRejectsCyclesMissingConnectionsAndNonMinimalTrees) {
    WeightedUndirectedGraph<int, int> graph;
    for (int i = 0; i < 3; ++i)
        ASSERT_TRUE(graph.addVertex(i));
    ASSERT_TRUE(graph.addEdge(0, 1, 1));
    ASSERT_TRUE(graph.addEdge(1, 2, 2));
    ASSERT_TRUE(graph.addEdge(0, 2, 10));
    auto valid = findMinimumSpanningForest(graph);
    ASSERT_TRUE(valid);
    auto invalid = *valid;
    invalid.edgeIds[1] = 2;
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
    invalid = *valid;
    invalid.edgeIds[1] = invalid.edgeIds[0];
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
    invalid = *valid;
    invalid.edgeIds.pop_back();
    invalid.componentCount = 2;
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
    invalid = *valid;
    invalid.vertexIds[0] = 99;
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
    invalid = *valid;
    invalid.edgeIds[1] = 99;
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
    invalid = *valid;
    invalid.componentCount = 99;
    EXPECT_FALSE(validateMinimumSpanningForest(graph, invalid));
}

// Независимый эталон: полный перебор подмножеств ребер с проверкой связности матрицей
TEST(SpanningForest, MatchesExhaustiveSearchOnSmallWeightedGraphs) {
    std::mt19937 random(123);
    for (int trial = 0; trial < 50; ++trial) {
        WeightedUndirectedGraph<int, int> graph;
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(graph.addVertex(i));
        for (VertexId i = 0; i < 5; ++i) {
            for (VertexId j = i + 1; j < 5; ++j) {
                if (random() % 3 != 0) {
                    ASSERT_TRUE(graph.addEdge(i, j, static_cast<int>(random() % 15) - 7));
                }
            }
        }
        const auto edges = graph.edgeIds();
        auto result = findMinimumSpanningForest(graph);
        ASSERT_TRUE(result);
        bool originalConnections[5][5]{};
        for (int i = 0; i < 5; ++i)
            originalConnections[i][i] = true;
        for (const auto id : edges) {
            const auto& edge = graph.edge(id)->get();
            originalConnections[edge.firstVertexId][edge.secondVertexId] = true;
            originalConnections[edge.secondVertexId][edge.firstVertexId] = true;
        }
        for (int k = 0; k < 5; ++k)
            for (int i = 0; i < 5; ++i)
                for (int j = 0; j < 5; ++j)
                    originalConnections[i][j] = originalConnections[i][j] ||
                        (originalConnections[i][k] && originalConnections[k][j]);
        unsigned expectedComponents = 0;
        for (int i = 0; i < 5; ++i) {
            bool first = true;
            for (int j = 0; j < i; ++j)
                first = first && !originalConnections[i][j];
            if (first)
                ++expectedComponents;
        }
        EXPECT_EQ(result->componentCount, expectedComponents);
        int best = std::numeric_limits<int>::max();
        for (unsigned mask = 0; mask < (1u << edges.size()); ++mask) {
            bool connected[5][5]{};
            for (int i = 0; i < 5; ++i)
                connected[i][i] = true;
            int total = 0;
            for (std::size_t i = 0; i < edges.size(); ++i) {
                if (mask & (1u << i)) {
                    const auto& edge = graph.edge(edges[i])->get();
                    connected[edge.firstVertexId][edge.secondVertexId] = true;
                    connected[edge.secondVertexId][edge.firstVertexId] = true;
                    total += graph.weight(edges[i])->get();
                }
            }
            for (int k = 0; k < 5; ++k)
                for (int i = 0; i < 5; ++i)
                    for (int j = 0; j < 5; ++j)
                        connected[i][j] = connected[i][j] || (connected[i][k] && connected[k][j]);
            bool spans = true;
            for (const auto id : edges) {
                const auto& edge = graph.edge(id)->get();
                spans = spans && connected[edge.firstVertexId][edge.secondVertexId];
            }
            // Ограничение числа ребер исключает циклы при сохраненной связности.
            unsigned count = 0;
            for (unsigned bits = mask; bits; bits >>= 1)
                count += bits & 1u;
            if (spans && count == 5 - expectedComponents)
                best = std::min(best, total);
        }
        int total = 0;
        for (const auto id : result->edgeIds)
            total += graph.weight(id)->get();
        EXPECT_EQ(total, best) << trial;
        EXPECT_TRUE(validateMinimumSpanningForest(graph, *result));
    }
}

TEST(SpanningForestApplication, CopiesTopologyKeepsIdsAndInvalidatesResultOnlyOnSuccess) {
    Graph source;
    ASSERT_TRUE(source.addVertexWithId(2, {"A"}));
    ASSERT_TRUE(source.addVertexWithId(8, {"B"}));
    ASSERT_TRUE(source.addEdgeWithId(7, 2, 8));
    SpanningForestApplication application;
    ASSERT_TRUE(application.copyGraphWithInitialWeight(source, 4));
    ASSERT_TRUE(application.computeForest());
    EXPECT_EQ(application.computation()->totalWeight, 4);
    EXPECT_GE(application.computation()->elapsedMicroseconds, 0);
    EXPECT_EQ(application.graph().edgeIds()[0], 7);
    EXPECT_FALSE(application.setWeight(99, 1));
    EXPECT_FALSE(application.setWeight(7, std::numeric_limits<double>::infinity()));
    EXPECT_FALSE(
        application.copyGraphWithInitialWeight(source, std::numeric_limits<double>::quiet_NaN()));
    EXPECT_TRUE(application.computation());
    ASSERT_TRUE(application.setWeight(7, -2));
    EXPECT_FALSE(application.computation());
    ASSERT_TRUE(application.computeForest());
    EXPECT_EQ(application.computation()->totalWeight, -2);
    EXPECT_EQ(source.vertexCount(), 2);
    EXPECT_EQ(source.edgeCount(), 1);
    EXPECT_EQ(source.vertex(8)->get().data.label, "B");
    const auto path = std::filesystem::temp_directory_path() /
        ("dor3-forest-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".csv");
    ASSERT_TRUE(application.exportEdgesCsv(path));
    std::ifstream input(path);
    std::string header, row;
    std::getline(input, header);
    std::getline(input, row);
    EXPECT_EQ(header, "Edge,FirstVertex,SecondVertex,Weight,Selected");
    EXPECT_EQ(row, "7,2,8,-2,true");
    input.close();
    std::filesystem::remove(path);
    ASSERT_TRUE(application.copyGraphWithInitialWeight(source, 2));
    EXPECT_FALSE(application.computation());
    ASSERT_TRUE(source.removeEdge(7));
    EXPECT_EQ(application.graph().edgeCount(), 1);
    EXPECT_FALSE(application.exportEdgesCsv(path));
}
