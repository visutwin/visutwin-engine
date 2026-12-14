// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// Port of upstream xr/vr-basic.
//
// The Studio, a room with its lighting baked into its textures, in a VR session; the window
// mirrors the left eye. Before the session, drag to orbit around the table.
//
// DEVIATION: X starts and ends the session (upstream: a button on the page, and Escape, which
// closes this window).
// DEVIATION: without an OpenXR headset the session runs on the simulated one, so stereo shows on
// any machine: the arrow keys turn the head, W and S move it. Upstream reports "not available".
// DEVIATION: the camera hangs under a rig entity, the session's reference space, where upstream
// parents it to the root.
//
#include <cmath>
#include <cstdlib>
#include <memory>

#include <spdlog/spdlog.h>

#include "exampleApp.h"
#include "extras/script/cameraControls.h"
#include "framework/assets/asset.h"
#include "framework/xr/openxr/openXrBackend.h"
#include "framework/xr/simulatedXrBackend.h"
#include "framework/xr/xrManager.h"
#include "platform/input/keyboard.h"

using namespace visutwin::canvas;

class VrBasicExample final : public ExampleApp
{
public:
    VrBasicExample() : ExampleApp({}) {}

protected:
    void configureDevice(GraphicsDeviceOptions& options) override
    {
        // The runtime, where there is one, has a say in the device a session will share.
        _openXr = createOpenXrBackend();
        if (_openXr) {
            _openXr->configureGraphicsDevice(options);
        }
    }

    void configure(AppOptions& options) override
    {
        _xr = std::make_shared<XrManager>();
        options.xr = _xr;
    }

    bool create() override
    {
        _studioAsset = std::make_unique<Asset>("studio", AssetType::CONTAINER, assetPath("models/xr-studio.glb"));
        auto* container = _studioAsset->resourceAs<ContainerResource>();
        if (!container) {
            spdlog::error("VR Basic needs models/xr-studio.glb");
            return false;
        }
        // The Studio's lighting is baked into its textures: no lights.
        root()->addChild(container->instantiateRenderEntity());

        // The session's reference space is the camera's parent. With the local-floor space the
        // origin is the floor in the middle of the Studio, facing the window wall.
        _rig = new Entity();
        _rig->setEngine(engine());
        _rig->setName("rig");
        root()->addChild(_rig);

        Entity* camera = createCamera(Vector3(2.1f, 1.6f, 1.55f));
        _rig->addChild(camera);
        _camera = camera->findComponent<CameraComponent>();
        if (!_camera || !_camera->camera()) {
            return false;
        }
        _camera->camera()->setNearClip(0.05f);
        _camera->camera()->setFarClip(30.0f);

        // Orbits the table, within the walls; the controls leave the camera alone in a session.
        CameraControls* controls = addOrbitControls(camera, Vector3(0.0f, 0.95f, -1.1f));
        if (!controls) {
            return false;
        }
        controls->setEnablePan(false);
        controls->setPitchRange(Vector2(-70.0f, 5.0f));
        controls->setZoomRange(Vector2(1.5f, 3.5f));

        // A headset where there is one, the simulated one otherwise.
        if (_openXr && _openXr->isAvailable(XrSessionType::Vr)) {
            _xr->setBackend(_openXr);
            spdlog::info("Immersive VR is available through OpenXR");
        } else {
            SimulatedXrOptions simulated;
            simulated.viewWidth = 900;
            simulated.viewHeight = 700;
            const float halfVertical = 0.6f;
            const float halfHorizontal = std::atan(std::tan(halfVertical) * 900.0f / 700.0f);
            simulated.fov = {-halfHorizontal, halfHorizontal, halfVertical, -halfVertical};
            _simulated = std::make_shared<SimulatedXrBackend>(simulated);
            _xr->setBackend(_simulated);
            spdlog::info("No OpenXR headset: immersive VR runs on the simulated headset "
                "(arrow keys turn the head, W and S move it)");
        }
        _xr->on("start", [] { spdlog::info("Immersive VR session has started"); });
        _xr->on("end", [] { spdlog::info("Immersive VR session has ended"); });
        spdlog::info("Keys: X starts and ends the session");
        // A capture drops the keyboard: VISUTWIN_XR_START=1 starts the session with the example.
        if (const char* start = std::getenv("VISUTWIN_XR_START"); start && start[0] == '1') {
            toggleSession();
        }
        return true;
    }

    void update(const float dt) override
    {
        const auto* keyboard = engine()->keyboard();
        if (!keyboard) {
            return;
        }
        if (keyboard->wasPressed(Key::X)) {
            toggleSession();
        }
        if (_simulated && _xr->active()) {
            const float turn = 60.0f * dt;
            _yaw += (keyboard->isPressed(Key::Left) ? turn : 0.0f) - (keyboard->isPressed(Key::Right) ? turn : 0.0f);
            _pitch += (keyboard->isPressed(Key::Up) ? turn : 0.0f) - (keyboard->isPressed(Key::Down) ? turn : 0.0f);
            const Quaternion rotation = Quaternion::fromEulerAngles(_pitch, _yaw, 0.0f);
            const float step = (keyboard->isPressed(Key::W) ? 1.5f : 0.0f) - (keyboard->isPressed(Key::S) ? 1.5f : 0.0f);
            _position = _position + rotation * Vector3(0.0f, 0.0f, -step * dt);
            _simulated->setHeadPose({_position, rotation});
        }
    }

    void toggleSession()
    {
        if (_xr->active()) {
            _xr->end();
            return;
        }
        XrSessionOptions options;
        options.type = XrSessionType::Vr;
        options.spaceType = XrSpaceType::LocalFloor;
        _xr->start(_camera, options, [](const std::string* error) {
            if (error) {
                spdlog::warn("Immersive VR failed to start: {}", *error);
            }
        });
    }

    void destroy() override
    {
        _xr->end();
        _xr->setBackend(nullptr);
        _simulated.reset();
        _openXr.reset();
    }

private:
    std::shared_ptr<XrManager> _xr;
    std::shared_ptr<SimulatedXrBackend> _simulated;
    std::shared_ptr<XrBackend> _openXr;
    std::unique_ptr<Asset> _studioAsset;
    Entity* _rig = nullptr;
    CameraComponent* _camera = nullptr;
    Vector3 _position{0.0f, 1.6f, 0.0f};
    float _yaw = 0.0f;
    float _pitch = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(VrBasicExample)
