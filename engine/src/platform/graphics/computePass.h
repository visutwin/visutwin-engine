// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.10.2026
//
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "renderPass.h"

namespace visutwin::canvas
{
    class Compute;

    /**
     * A frame pass dispatching computes in order at its place in the frame (e.g. a camera's after
     * passes). It has no target, so it starts no device pass and the graph merges nothing across
     * it; both backends order the dispatches with the passes around it. The computes are borrowed:
     * they must outlive the pass or be removed from it.
     */
    class ComputePass : public RenderPass
    {
    public:
        explicit ComputePass(const std::shared_ptr<GraphicsDevice>& device, std::vector<Compute*> computes = {});

        /// Dispatched in order; edit to change them.
        std::vector<Compute*>& computes() { return _computes; }
        const std::vector<Compute*>& computes() const { return _computes; }

        void setName(const std::string& name) { _name = name; }

        void execute() override;

    private:
        std::vector<Compute*> _computes;
    };
}
