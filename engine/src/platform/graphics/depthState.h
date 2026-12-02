// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.11.2025
//
#pragma once

#include <cstdint>
#include <memory>

#include "stencilParameters.h"

namespace visutwin::canvas
{
    /**
     * How a fragment's depth is tested and written. Create several and share them rather than
     * mutating one in use.
     */
    class DepthState
    {
    public:
        /**
         * Equal keys mean equal pipeline state: only depthWrite, depthTest and func take part
         * (the biases are encoder state, not pipeline state).
         */
        uint32_t key() const { return _key; }

        bool depthWrite() const { return _depthWrite; }
        void setDepthWrite(bool value) {
            _depthWrite = value;
            updateKey();
        }

        bool depthTest() const { return _depthTest; }
        void setDepthTest(bool value) {
            _depthTest = value;
            updateKey();
        }

        /**
         * LessEqual by default (the skybox at cleared depth 1 needs it); Greater draws only behind
         * what is already rendered. Ignored while depthTest is false.
         */
        CompareFunction func() const { return _func; }
        void setFunc(CompareFunction value) {
            _func = value;
            updateKey();
        }

        // Constant bias in depth-buffer units; negative pulls toward the camera (standard [0,1]
        // depth), e.g. a decal over its surface.
        float depthBias() const { return _depthBias; }
        void setDepthBias(float value) { _depthBias = value; }

        // Bias scaled by the depth slope, for slanted surfaces.
        float slopeDepthBias() const { return _slopeDepthBias; }
        void setSlopeDepthBias(float value) { _slopeDepthBias = value; }

        bool hasDepthBias() const { return _depthBias != 0.0f || _slopeDepthBias != 0.0f; }

        /** Depth write off, for transparent materials. */
        static DepthState noWrite() {
            DepthState state;
            state.setDepthWrite(false);
            return state;
        }

        /// The default: test LESS_EQUAL, write. Shared: never mutate it.
        static const std::shared_ptr<DepthState>& defaultState() {
            static const auto state = std::make_shared<DepthState>();
            return state;
        }

        /// No test, no write: what a fullscreen quad composites with. Shared: never mutate it.
        static const std::shared_ptr<DepthState>& noDepth() {
            static const auto state = [] {
                auto s = std::make_shared<DepthState>();
                s->setDepthTest(false);
                s->setDepthWrite(false);
                return s;
            }();
            return state;
        }

    private:
        void updateKey() {
            _key = (_depthWrite ? 0u : 1u) | (_depthTest ? 0u : 2u)
                 | (static_cast<uint32_t>(_func) << 2);
        }

        uint32_t _key = 0;
        bool _depthWrite = true;
        bool _depthTest = true;
        CompareFunction _func = CompareFunction::LessEqual;
        float _depthBias = 0.0f;
        float _slopeDepthBias = 0.0f;
    };
}
