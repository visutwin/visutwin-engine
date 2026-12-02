// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.11.2025
//
#pragma once

#include <cstdint>

#include <string>
#include <vector>

namespace visutwin::canvas
{
    class GraphicsDevice;

    /** Base of a resource format in a BindGroupFormat. */
    class BindBaseFormat {
    public:
        BindBaseFormat(const std::string& name, uint32_t visibility): _name(name), _visibility(visibility) {}

    protected:
        std::string _name;
        uint32_t _visibility;
    };

    /** The layout and stage visibility of the resources a shader binds. */
    class BindGroupFormat {
    public:
        BindGroupFormat(GraphicsDevice* graphicsDevice, const std::vector<BindBaseFormat*>& formats);

        uint32_t key() const { return _id; }

    private:
        uint32_t _id;

    };
}
