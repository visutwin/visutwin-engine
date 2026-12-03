// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
#include "displayHeadroom.h"

#include <SDL3/SDL.h>

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace visutwin::canvas
{
    double displayHdrHeadroom(SDL_Window* window)
    {
#ifdef __APPLE__
        using IdFn = void* (*)(void*, SEL);
        using DoubleFn = double (*)(void*, SEL);
        void* screen = nullptr;
        if (window) {
            if (void* nsWindow = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                    SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr)) {
                screen = reinterpret_cast<IdFn>(objc_msgSend)(nsWindow, sel_registerName("screen"));
            }
        }
        if (!screen) {
            if (auto* screenClass = reinterpret_cast<void*>(objc_getClass("NSScreen"))) {
                screen = reinterpret_cast<IdFn>(objc_msgSend)(screenClass, sel_registerName("mainScreen"));
            }
        }
        if (!screen) {
            return 1.0;
        }
        return reinterpret_cast<DoubleFn>(objc_msgSend)(screen,
            sel_registerName("maximumPotentialExtendedDynamicRangeColorComponentValue"));
#else
        (void)window;
        return 0.0;
#endif
    }
}
