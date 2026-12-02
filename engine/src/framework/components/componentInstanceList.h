// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.09.2026
//
// The live instances of one component type, in CREATION order.
//
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "component.h"

namespace visutwin::canvas
{
    /**
     * @brief Creation-ordered list of a component type's live instances.
     * @ingroup group_framework_ecs
     *
     * The ORDER is a contract (draw ties, light slots, script order). A removal leaves a NULL,
     * found by binary search on the serial, and items() closes the holes in order (AGENTS.md,
     * component lists). A loop over items() checks each entry for null and does not call items()
     * again for the type once a component may have been destroyed inside it. Main thread only.
     */
    template <class T>
    class ComponentInstanceList
    {
    public:
        /// At its creation position: usually appended, inserted for a component listed late.
        void add(T* component)
        {
            const std::uint64_t serial = static_cast<const Component*>(component)->_instanceSerial;
            if (_serials.empty() || serial > _serials.back()) {
                _items.push_back(component);
                _serials.push_back(serial);
                return;
            }
            const auto it = std::lower_bound(_serials.begin(), _serials.end(), serial);
            const auto slot = it - _serials.begin();
            _items.insert(_items.begin() + slot, component);
            _serials.insert(it, serial);
        }

        /// Takes a component out without moving the others. O(log n).
        void remove(T* component)
        {
            const std::uint64_t serial = static_cast<const Component*>(component)->_instanceSerial;
            const auto it = std::lower_bound(_serials.begin(), _serials.end(), serial);
            if (it == _serials.end() || *it != serial) {
                return;
            }
            const auto slot = static_cast<std::size_t>(it - _serials.begin());
            if (_items[slot] == component) {
                _items[slot] = nullptr;
                ++_holes;
            }
        }

        /// The live components in creation order, with no holes.
        const std::vector<T*>& items()
        {
            if (_holes != 0) {
                compact();
            }
            return _items;
        }

        /// Without compacting, for a caller that may run inside another loop over items().
        template <class Visitor>
        void forEachLive(Visitor&& visit) const
        {
            // By index: the visitor may add a component.
            for (std::size_t i = 0; i < _items.size(); ++i) {
                if (T* component = _items[i]) {
                    visit(component);
                }
            }
        }

        /// For tests.
        [[nodiscard]] std::size_t pendingHoles() const { return _holes; }

    private:
        void compact()
        {
            std::size_t write = 0;
            for (std::size_t read = 0; read < _items.size(); ++read) {
                if (_items[read]) {
                    _items[write] = _items[read];
                    _serials[write] = _serials[read];
                    ++write;
                }
            }
            _items.resize(write);
            _serials.resize(write);
            _holes = 0;
        }

        // Serials beside the pointers, so neither removal nor compaction touches a component.
        std::vector<T*> _items;
        std::vector<std::uint64_t> _serials;
        std::size_t _holes = 0;
    };
}
