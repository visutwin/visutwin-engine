// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.11.2025
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include "core/utils.h"

namespace visutwin::canvas
{
    // Blend factors (indices into the Metal blend factor array).
    constexpr int BLENDMODE_ZERO = 0;
    constexpr int BLENDMODE_ONE = 1;
    constexpr int BLENDMODE_SRC_COLOR = 2;
    constexpr int BLENDMODE_ONE_MINUS_SRC_COLOR = 3;
    constexpr int BLENDMODE_DST_COLOR = 4;
    constexpr int BLENDMODE_ONE_MINUS_DST_COLOR = 5;
    constexpr int BLENDMODE_SRC_ALPHA = 6;
    constexpr int BLENDMODE_SRC_ALPHA_SATURATE = 7;
    constexpr int BLENDMODE_ONE_MINUS_SRC_ALPHA = 8;
    constexpr int BLENDMODE_DST_ALPHA = 9;
    constexpr int BLENDMODE_ONE_MINUS_DST_ALPHA = 10;
    constexpr int BLENDMODE_CONSTANT = 11;
    constexpr int BLENDMODE_ONE_MINUS_CONSTANT = 12;

    // Dual-source factors read the fragment's SECOND colour output: only with
    // supportsDualSourceBlending() and a shader declaring both outputs on attachment 0.
    constexpr int BLENDMODE_SRC1_COLOR = 13;
    constexpr int BLENDMODE_ONE_MINUS_SRC1_COLOR = 14;
    constexpr int BLENDMODE_SRC1_ALPHA = 15;
    constexpr int BLENDMODE_ONE_MINUS_SRC1_ALPHA = 16;

    // Blend equation constants
    constexpr int BLENDEQUATION_ADD = 0;
    constexpr int BLENDEQUATION_SUBTRACT = 1;
    constexpr int BLENDEQUATION_REVERSE_SUBTRACT = 2;
    constexpr int BLENDEQUATION_MIN = 3;
    constexpr int BLENDEQUATION_MAX = 4;

    /**
     * How fragment output is blended into a render target. Create several and share them rather
     * than mutating one in use.
     */
    class BlendState
    {
    public:
        BlendState();

        /// Attachment 0's blend and write mask, and alpha to coverage.
        uint32_t key() const {  return static_cast<uint32_t>(_target0.to_ulong()); }

        /// Attachments 1-3 states that differ from attachment 0's (0 when none), for the pipeline key.
        uint32_t attachmentsKey() const;

        bool enabled() const;

        bool redWrite() const;
        bool greenWrite() const;
        bool blueWrite() const;
        bool alphaWrite() const;

        int colorOp() const;
        int colorSrcFactor() const;
        int colorDstFactor() const;

        int alphaOp() const;
        int alphaSrcFactor() const;
        int alphaDstFactor() const;

        bool usesDualSourceBlending() const;

        /// Alpha decides how many samples of a multisampled pixel the fragment covers.
        bool alphaToCoverage() const;
        void setAlphaToCoverage(bool value);

        /// Attachment `index`'s state: its own when setAttachment gave it one, else attachment 0's.
        BlendState attachment(int index) const;

        /// Gives attachment `index` (1-3) `state`'s attachment-0 blend and mask. Without independent
        /// blending the device uses attachment 0's everywhere.
        void setAttachment(int index, const BlendState& state);
        bool hasAttachmentStates() const { return _attachmentsSet != 0; }

        void setEnabled(bool value);
        void setColorOp(int op);
        void setColorSrcFactor(int factor);
        void setColorDstFactor(int factor);
        void setAlphaOp(int op);
        void setAlphaSrcFactor(int factor);
        void setAlphaDstFactor(int factor);
        void setRedWrite(bool value);
        void setGreenWrite(bool value);
        void setBlueWrite(bool value);
        void setAlphaWrite(bool value);


        // src * srcAlpha + dst * (1 - srcAlpha)
        static BlendState alphaBlend();

        // dst * src (the shadow catcher)
        static BlendState multiplicativeBlend();

        // src * srcAlpha + dst
        static BlendState additiveBlend();

        /// Blending off, every channel written. SHARED: never mutate it.
        static const std::shared_ptr<BlendState>& noBlend();

    private:
        BitPacking _target0;

        // Attachments 1-3 with their own state (alpha to coverage cleared), flagged in _attachmentsSet.
        std::array<uint32_t, 3> _attachments{};
        uint32_t _attachmentsSet = 0;

        uint32_t getField(const BitPacking& bits, const int shift, const uint32_t mask) const {
            return ((bits.to_ulong() >> shift) & mask);
        }

        void setField(int shift, uint32_t mask, uint32_t value);
    };
}
