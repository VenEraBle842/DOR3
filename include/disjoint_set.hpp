#pragma once

#include "sequence/array_sequence.hpp"
#include <utility>

// Позиции элементов принадлежат диапазону [0, size)
class DisjointSet {
    ArraySequence<std::size_t> parents_;
    ArraySequence<std::size_t> sizes_;
    std::size_t componentCount_;

public:
    explicit DisjointSet(std::size_t size)
        : parents_(size), sizes_(size, 1), componentCount_(size) {
        for (std::size_t i = 0; i < size; ++i)
            parents_[i] = i;
    }

    std::size_t representative(std::size_t position) {
        auto root = position;
        while (parents_[root] != root)
            root = parents_[root];
        while (position != root) {
            const auto next = parents_[position];
            parents_[position] = root;
            position = next;
        }
        return root;
    }

    bool unite(std::size_t first, std::size_t second) {
        first = representative(first);
        second = representative(second);
        if (first == second)
            return false;
        if (sizes_[first] < sizes_[second])
            std::swap(first, second);
        parents_[second] = first;
        sizes_[first] += sizes_[second];
        --componentCount_;
        return true;
    }

    std::size_t componentCount() const noexcept {
        return componentCount_;
    }
};
