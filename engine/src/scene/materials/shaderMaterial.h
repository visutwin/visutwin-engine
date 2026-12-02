// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 10.02.2026
//
#pragma once

#include <memory>
#include <string>

#include "material.h"
#include "platform/graphics/graphicsDevice.h"

namespace visutwin::canvas
{
    class GraphicsDevice;

    /**
     * @brief Shader source written once per backend language.
     *
     * A backend accepts only its own language, so a material for both carries both strings.
     * GLSL is one string compiled per stage with VT_VERTEX_SHADER / VT_FRAGMENT_SHADER
     * defined, entry point main(); MSL uses the constructor's named entry points.
     */
    struct ShaderSourceSet
    {
        std::string msl;
        std::string glsl;

        /// Source for `language`, or an empty string when this set has none.
        [[nodiscard]] const std::string& forLanguage(ShaderLanguage language) const;
    };

    /**
     * @brief Custom material with user-defined vertex and fragment shader entry points.
     * @ingroup group_scene_materials
     *
     * The single-string form is MSL-only; prefer the ShaderSourceSet overload.
     */
    class ShaderMaterial : public Material
    {
    public:
        ShaderMaterial(const std::shared_ptr<GraphicsDevice>& device, const std::string& uniqueName,
            const std::string& vertexEntry = "vertexShader", const std::string& fragmentEntry = "fragmentShader",
            const std::string& sourceCode = "");

        ShaderMaterial(const std::shared_ptr<GraphicsDevice>& device, const std::string& uniqueName,
            const std::string& vertexEntry, const std::string& fragmentEntry,
            const ShaderSourceSet& sources);

        /// Over a shader built elsewhere (getOrCreateSlangShader), with its own entry points.
        ShaderMaterial(const std::string& uniqueName, const std::shared_ptr<Shader>& shader);

    private:
        void createShaderOverride(const std::shared_ptr<GraphicsDevice>& device,
            const std::string& uniqueName, const std::string& vertexEntry,
            const std::string& fragmentEntry, const std::string& sourceCode);
    };
}
