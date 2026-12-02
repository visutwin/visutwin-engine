// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
#pragma once

#include <string>

#include "script.h"
#include "scriptRegistry.h"

namespace visutwin::canvas
{
    class Engine;

    /**
     * The data of one annotation; an AnnotationManager draws it and handles interaction.
     * Fires `annotation:add` / `annotation:remove` on the engine, and `label:set`,
     * `title:set`, `text:set`, `hover` (bool), `show` and `hide` on itself.
     */
    class Annotation : public Script
    {
    public:
        SCRIPT_NAME("annotation")

        // Public so the AnnotationManager can reach the owning entity.
        using Script::entity;

        /// Shown on the hotspot circle.
        const std::string& label() const { return _label; }
        void setLabel(const std::string& value)
        {
            _label = value;
            fire("label:set", value);
        }

        /// The tooltip's title.
        const std::string& title() const { return _title; }
        void setTitle(const std::string& value)
        {
            _title = value;
            fire("title:set", value);
        }

        /// The tooltip's text.
        const std::string& text() const { return _text; }
        void setText(const std::string& value)
        {
            _text = value;
            fire("text:set", value);
        }

        /// Fires `annotation:add` here, once the manager has initialized.
        void postInitialize() override;

    private:
        std::string _label;
        std::string _title;
        std::string _text;
    };
}

REGISTER_SCRIPT(visutwin::canvas::Annotation, "annotation")
