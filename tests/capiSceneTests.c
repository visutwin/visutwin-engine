/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2025-2026 Arnis Lektauers
 *
 * Created by Arnis Lektauers on 03.12.2026
 *
 * Saved scenes through the C API on the null backend: a scene of lights, cameras, primitives with
 * a textured material, a mesh made from arrays, a decal and a glTF model with an edited node is
 * saved, loaded into a second engine with every value back, and saved again to the same text.
 */
#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "visutwin/visutwin.h"

static int checks = 0;
static int failures = 0;

static void check(int condition, const char* what)
{
    ++checks;
    if (!condition) {
        ++failures;
    }
    printf("%s %s\n", condition ? "  ok  " : "  FAIL", what);
    if (!condition && vt_last_error()[0]) {
        printf("        last error: %s\n", vt_last_error());
    }
}

static vt_property property(const char* name)
{
    vt_property handle = 0;
    if (vt_property_find(name, &handle) != VT_OK) {
        printf("  FAIL no property %s\n", name);
        ++failures;
    }
    return handle;
}

static vt_engine* createEngine(void)
{
    vt_engine_desc desc;
    vt_engine* engine = NULL;
    memset(&desc, 0, sizeof(desc));
    desc.size = sizeof(desc);
    desc.backend = VT_BACKEND_NULL;
    desc.width = 320;
    desc.height = 200;
    return vt_engine_create(&desc, &engine) == VT_OK ? engine : NULL;
}

/* The file's text with every "id" line dropped: ids are new in every engine. */
static char* readWithoutIds(const char* path)
{
    FILE* file = fopen(path, "rb");
    char line[4096];
    size_t capacity = 1 << 16, used = 0;
    char* out;
    if (!file) {
        return NULL;
    }
    out = malloc(capacity);
    out[0] = '\0';
    while (fgets(line, sizeof(line), file)) {
        size_t length;
        if (strstr(line, "\"id\":")) {
            continue;
        }
        length = strlen(line);
        while (used + length + 1 > capacity) {
            capacity *= 2;
            out = realloc(out, capacity);
        }
        memcpy(out + used, line, length + 1);
        used += length;
    }
    fclose(file);
    return out;
}

static int nearf(float a, float b)
{
    return fabsf(a - b) < 1e-5f;
}

int main(void)
{
    vt_engine* engine = createEngine();
    vt_engine* copy = createEngine();
    vt_resource scene = 0, copyScene = 0, texture = 0, atlas = 0, material = 0, mesh = 0;
    vt_entity sun = 0, viewer = 0, box = 0, child = 0, tri = 0, decal = 0, model = 0, part = 0, found = 0;
    vt_entity parts[16];
    char file[1024], directory[512], saved[1024], resaved[1024], partPath[256], text[256];
    size_t count = 0, length = 0;
    uint32_t warnings = 99;
    float value = 0.0f;
    int32_t flag = 0;
    vt_vec3 position;
    vt_color color;

    setvbuf(stdout, NULL, _IONBF, 0);
    check(engine != NULL && copy != NULL, "two null-backend engines");
    check(vt_engine_scene(engine, &scene) == VT_OK && vt_engine_scene(copy, &copyScene) == VT_OK, "with their scenes");

    /* ---- A scene to save ---- */
    check(vt_entity_create(engine, 0, "Sun", &sun) == VT_OK && vt_component_add(engine, sun, "light") == VT_OK &&
        vt_set_text(engine, sun, property("light.type"), "directional") == VT_OK &&
        vt_set_float(engine, sun, property("light.intensity"), 2.5f) == VT_OK &&
        vt_set_bool(engine, sun, property("light.castShadows"), 1) == VT_OK, "a directional light");
    check(vt_entity_create(engine, 0, "Viewer", &viewer) == VT_OK && vt_component_add(engine, viewer, "camera") == VT_OK &&
        vt_set_float(engine, viewer, property("camera.fov"), 50.0f) == VT_OK &&
        vt_set_float(engine, viewer, property("camera.motionBlurShutter"), 1.25f) == VT_OK &&
        vt_set_bool(engine, viewer, property("camera.motionBlurEnabled"), 1) == VT_OK &&
        vt_component_add(engine, viewer, "cameraControls") == VT_OK &&
        vt_set_float(engine, viewer, property("cameraControls.zoomDamping"), 0.5f) == VT_OK,
        "a camera with motion blur and orbit controls");

    snprintf(file, sizeof(file), "%s/textures/checkboard.png", VT_TEST_ASSETS);
    check(vt_texture_load(engine, file, VT_TEXTURE_MIPMAPS | VT_TEXTURE_CLAMP, &texture) == VT_OK &&
        vt_material_create(engine, &material) == VT_OK &&
        vt_material_set_texture(engine, material, "diffuseMap", texture) == VT_OK, "a textured material");
    color.r = 0.8f; color.g = 0.2f; color.b = 0.1f; color.a = 1.0f;
    check(vt_set_color(engine, material, property("standard.diffuse"), color) == VT_OK &&
        vt_set_float(engine, material, property("standard.gloss"), 0.35f) == VT_OK, "with its colour and gloss");
    position.x = 1.0f; position.y = 2.0f; position.z = 3.0f;
    check(vt_entity_create(engine, 0, "Box", &box) == VT_OK && vt_component_add(engine, box, "render") == VT_OK &&
        vt_set_string(engine, box, property("render.type"), "box") == VT_OK &&
        vt_set_vec3(engine, box, property("node.position"), position) == VT_OK &&
        vt_render_set_material(engine, box, material) == VT_OK, "a box drawn with it");
    check(vt_entity_create(engine, box, "Hidden", &child) == VT_OK &&
        vt_set_bool(engine, child, property("node.enabled"), 0) == VT_OK, "a disabled child under it");
    {
        const float positions[] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};
        const uint32_t indices[] = {0, 1, 2, 2, 1, 3};
        vt_mesh_desc desc;
        memset(&desc, 0, sizeof(desc));
        desc.size = sizeof(desc);
        desc.vertex_count = 4;
        desc.positions = positions;
        desc.index_count = 6;
        desc.indices = indices;
        check(vt_mesh_create(engine, &desc, &mesh) == VT_OK && vt_entity_create(engine, 0, "Quad", &tri) == VT_OK &&
            vt_component_add(engine, tri, "render") == VT_OK && vt_render_set_material(engine, tri, material) == VT_OK &&
            vt_render_set_mesh(engine, tri, mesh) == VT_OK, "a mesh made from arrays, sharing the material");
    }
    check(vt_entity_create(engine, 0, "Decal", &decal) == VT_OK && vt_component_add(engine, decal, "decal") == VT_OK &&
        vt_decal_set_texture(engine, decal, "image", texture) == VT_OK &&
        vt_set_float(engine, decal, property("decal.opacity"), 0.6f) == VT_OK, "a decal with an image");

    snprintf(file, sizeof(file), "%s/models/geometry-camera-light.glb", VT_TEST_ASSETS);
    check(vt_gltf_load(engine, file, 0, &model) == VT_OK &&
        vt_entity_children(engine, model, parts, 16, &count) == VT_OK && count > 0, "a glTF model");
    part = parts[0];
    position.x = -4.0f; position.y = 0.5f; position.z = 7.0f;
    check(vt_set_vec3(engine, part, property("node.position"), position) == VT_OK &&
        vt_entity_path(engine, part, partPath, sizeof(partPath), &length) == VT_OK, "one of its nodes is moved");

    snprintf(file, sizeof(file), "%s/cubemaps/studio-env-atlas.png", VT_TEST_ASSETS);
    check(vt_texture_load(engine, file, VT_TEXTURE_ENV_ATLAS, &atlas) == VT_OK &&
        vt_scene_set_environment(engine, atlas) == VT_OK &&
        vt_set_float(engine, scene, property("scene.exposure"), 1.7f) == VT_OK, "an environment and an exposure");
    check(vt_frame(engine, 1.0f / 60.0f, NULL) == VT_OK, "a frame draws it");

    /* ---- Saved ---- */
    snprintf(directory, sizeof(directory), "/tmp/visutwin-scene-test-%d", (int)getpid());
    snprintf(text, sizeof(text), "mkdir -p %s", directory);
    check(system(text) == 0, "a directory for the files");
    snprintf(saved, sizeof(saved), "%s/scene.json", directory);
    snprintf(resaved, sizeof(resaved), "%s/again.json", directory);
    check(vt_scene_save(engine, saved, &warnings) == VT_OK, "the scene is saved");
    check(warnings == 0, "with nothing left out");
    check(vt_scene_save(engine, "/no/such/dir/scene.json", NULL) == VT_ERROR_INVALID_ARGUMENT, "an unwritable file says so");

    /* ---- Loaded into another engine ---- */
    check(vt_scene_load(copy, "/no/such/scene.json", 0, NULL) == VT_ERROR_NOT_FOUND, "a missing file is not found");
    snprintf(file, sizeof(file), "%s/textures/checkboard.png", VT_TEST_ASSETS);
    check(vt_scene_load(copy, file, 0, NULL) == VT_ERROR_INVALID_ARGUMENT, "an image is not a scene");
    warnings = 99;
    check(vt_scene_load(copy, saved, 0, &warnings) == VT_OK && warnings == 0, "the scene loads with no warning");

    check(vt_entity_find(copy, "Sun", &found) == VT_OK && vt_get_float(copy, found, property("light.intensity"), &value) == VT_OK &&
        nearf(value, 2.5f) && vt_get_bool(copy, found, property("light.castShadows"), &flag) == VT_OK && flag == 1 &&
        vt_get_text(copy, found, property("light.type"), text, sizeof(text), &length) == VT_OK &&
        strcmp(text, "directional") == 0, "the light is back");
    check(vt_entity_find(copy, "Viewer", &found) == VT_OK && vt_get_float(copy, found, property("camera.fov"), &value) == VT_OK &&
        nearf(value, 50.0f) && vt_get_float(copy, found, property("camera.motionBlurShutter"), &value) == VT_OK &&
        nearf(value, 1.25f) && vt_get_bool(copy, found, property("camera.motionBlurEnabled"), &flag) == VT_OK && flag == 1 &&
        vt_get_float(copy, found, property("cameraControls.zoomDamping"), &value) == VT_OK && nearf(value, 0.5f),
        "the camera, its motion blur and its controls are back");
    check(vt_entity_find(copy, "Box", &found) == VT_OK && vt_get_vec3(copy, found, property("node.position"), &position) == VT_OK &&
        nearf(position.x, 1.0f) && nearf(position.y, 2.0f) && nearf(position.z, 3.0f) &&
        vt_get_text(copy, found, property("render.type"), text, sizeof(text), &length) == VT_OK && strcmp(text, "box") == 0,
        "the box is back where it was");
    check(vt_entity_find(copy, "Box/Hidden", &found) == VT_OK && vt_get_bool(copy, found, property("node.enabled"), &flag) == VT_OK &&
        flag == 0, "its child is back, disabled");
    check(vt_entity_find(copy, "Quad", &found) == VT_OK && vt_get_int(copy, found, property("render.meshInstanceCount"),
        &flag) == VT_OK && flag == 1, "the mesh made from arrays is back");
    check(vt_entity_find(copy, "Decal", &found) == VT_OK && vt_get_float(copy, found, property("decal.opacity"), &value) == VT_OK &&
        nearf(value, 0.6f), "the decal is back");
    check(vt_entity_find(copy, partPath, &found) == VT_OK && vt_get_vec3(copy, found, property("node.position"), &position) == VT_OK &&
        nearf(position.x, -4.0f) && nearf(position.y, 0.5f) && nearf(position.z, 7.0f), "the model's moved node keeps its edit");
    check(vt_get_float(copy, copyScene, property("scene.exposure"), &value) == VT_OK && nearf(value, 1.7f),
        "the scene's settings are back");
    check(vt_frame(copy, 1.0f / 60.0f, NULL) == VT_OK, "a frame draws the loaded scene");

    /* ---- Saved again: the same text ---- */
    check(vt_scene_save(copy, resaved, &warnings) == VT_OK && warnings == 0, "the loaded scene saves");
    {
        char* first = readWithoutIds(saved);
        char* second = readWithoutIds(resaved);
        check(first && second && strcmp(first, second) == 0, "to the same document, ids aside");
        free(first);
        free(second);
    }

    /* ---- What is named relative, and what is left out ---- */
    {
        char local[1024], third[1024], command[2048];
        vt_resource localTexture = 0, memoryTexture = 0, localMaterial = 0;
        vt_entity extra = 0, stamped = 0;
        vt_texture_desc desc;
        const unsigned char pixels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
        char* document;
        snprintf(local, sizeof(local), "%s/local.png", directory);
        snprintf(third, sizeof(third), "%s/third.json", directory);
        snprintf(command, sizeof(command), "cp %s/textures/checkboard.png %s", VT_TEST_ASSETS, local);
        check(system(command) == 0 && vt_texture_load(copy, local, 0, &localTexture) == VT_OK &&
            vt_material_create(copy, &localMaterial) == VT_OK &&
            vt_material_set_texture(copy, localMaterial, "normalMap", localTexture) == VT_OK &&
            vt_entity_create(copy, 0, "Extra", &extra) == VT_OK && vt_component_add(copy, extra, "render") == VT_OK &&
            vt_set_string(copy, extra, property("render.type"), "sphere") == VT_OK &&
            vt_render_set_material(copy, extra, localMaterial) == VT_OK, "an image beside the scene file");
        memset(&desc, 0, sizeof(desc));
        desc.size = sizeof(desc);
        desc.width = 2;
        desc.height = 2;
        desc.format = VT_PIXEL_RGBA8;
        desc.data = pixels;
        desc.data_size = sizeof(pixels);
        check(vt_texture_create(copy, &desc, &memoryTexture) == VT_OK && vt_entity_create(copy, 0, "Stamped", &stamped) == VT_OK &&
            vt_component_add(copy, stamped, "decal") == VT_OK &&
            vt_decal_set_texture(copy, stamped, "image", memoryTexture) == VT_OK, "and an image made in memory");
        check(vt_scene_save(copy, third, &warnings) == VT_OK && warnings == 1, "the image made in memory is left out, once");
        document = readWithoutIds(third);
        check(document && strstr(document, "\"file\": \"local.png\"") != NULL, "the image beside it is named relative to it");
        check(document && strstr(document, "\"file\": \"/") != NULL, "one elsewhere by its whole path");
        free(document);
        vt_entity_destroy(copy, extra);
        vt_entity_destroy(copy, stamped);
    }

    /* ---- Below a parent, twice ---- */
    {
        vt_entity holder = 0;
        size_t before = 0, after = 0;
        check(vt_entity_create(copy, 0, "Holder", &holder) == VT_OK && vt_scene_load(copy, saved, holder, NULL) == VT_OK &&
            vt_entity_children(copy, holder, NULL, 0, &before) == VT_OK && before == 6,
            "a scene loads below a parent");
        check(vt_scene_load(copy, saved, holder, NULL) == VT_OK && vt_entity_children(copy, holder, NULL, 0, &after) == VT_OK &&
            after == 12, "and again beside the first copy");
    }

    snprintf(text, sizeof(text), "rm -rf %s", directory);
    if (system(text) != 0) {
        printf("        could not remove %s\n", directory);
    }
    vt_engine_destroy(copy);
    vt_engine_destroy(engine);
    printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
