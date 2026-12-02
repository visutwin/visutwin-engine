// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.11.2025
//
#pragma once

#include <string>
#include <unordered_map>

namespace visutwin::canvas
{
    /**
     * Unique numerical ids for strings.
     */
    class StringIds
    {
    public:
        /**
         * A new id for a name not seen before.
         */
        int get(const std::string& name);

    private:
        std::unordered_map<std::string, int> _map;

        int _id = 0;
    };
}
