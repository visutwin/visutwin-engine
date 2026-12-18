// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.10.2026
//
// EventHandler::fire nested in a handler and a throwing handler, as upstream's cases: a once
// handler runs at most once, a nested fire neither repeats nor clears the outer one's list, a
// handler added during a fire joins later fires, a throw leaves no once handler or stale list. A
// handler removed DURING a fire is skipped (DEVIATION: upstream still calls it).

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/eventHandler.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    class Emitter final : public EventHandler
    {
    };
}

int main()
{
    std::cout << std::unitbuf;

    std::cout << "once\n";
    {
        Emitter e;
        int count = 0;
        const auto handle = e.once("test", [&] {
            ++count;
            if (count == 1) {
                e.fire("test");
            }
        });
        e.fire("test");
        check(count == 1 && handle->removed() && !e.hasEvent("test"),
            "a once handler firing its own event runs once and is gone");
    }
    {
        Emitter e;
        std::vector<std::string> calls;
        e.on("test", [&](const std::string& value) {
            calls.push_back("on:" + value);
            if (value == "outer") {
                e.fire("test", std::string("inner"));
            }
        });
        e.once("test", [&](const std::string& value) { calls.push_back("once:" + value); });
        e.fire("test", std::string("outer"));
        check(calls == std::vector<std::string>{"on:outer", "on:inner", "once:inner"},
            "a once handler consumed by a nested fire is not repeated by the outer one");
    }
    {
        Emitter e;
        std::vector<std::string> calls;
        e.once("test", [&](const std::string& value) {
            calls.push_back("a:" + value);
            if (value == "outer") {
                e.fire("test", std::string("inner"));
            }
        });
        e.once("test", [&](const std::string& value) { calls.push_back("b:" + value); });
        e.fire("test", std::string("outer"));
        check(calls == std::vector<std::string>{"a:outer", "b:inner"} && !e.hasEvent("test"),
            "each once handler runs once across nested fires");
    }
    {
        Emitter e;
        int count = 0;
        const auto handle = e.once("test", [&] {
            ++count;
            throw std::runtime_error("listener failed");
        });
        bool threw = false;
        try {
            e.fire("test");
        } catch (const std::runtime_error&) {
            threw = true;
        }
        e.fire("test");
        check(threw && handle->removed() && !e.hasEvent("test") && count == 1,
            "a once handler is removed even when it throws");
    }

    std::cout << "nested fires\n";
    {
        Emitter e;
        std::vector<std::string> calls;
        e.on("test", [&](const std::string& value) {
            calls.push_back("a:" + value);
            if (value == "outer") {
                e.fire("test", std::string("inner"));
            }
        });
        e.on("test", [&](const std::string& value) { calls.push_back("b:" + value); });
        e.fire("test", std::string("outer"));
        check(calls == std::vector<std::string>{"a:outer", "a:inner", "b:inner", "b:outer"},
            "the outer fire finishes its handlers after a nested one");
    }
    {
        Emitter e;
        std::vector<std::string> calls;
        e.on("test", [&](const std::string& value) {
            calls.push_back("a:" + value);
            if (value == "outer") {
                e.on("test", [&](const std::string& v) { calls.push_back("c:" + v); });
                e.fire("test", std::string("inner"));
            }
        });
        e.on("test", [&](const std::string& value) { calls.push_back("b:" + value); });
        e.fire("test", std::string("outer"));
        check(calls == std::vector<std::string>{"a:outer", "a:inner", "b:inner", "c:inner", "b:outer"},
            "a handler added during a fire takes part in a nested fire, not the outer one");
    }
    {
        Emitter e;
        std::vector<std::string> calls;
        EventHandlePtr handle;
        e.on("test", [&](const std::string& value) {
            calls.push_back("a:" + value);
            if (value == "outer") {
                e.fire("test", std::string("inner"));
            } else if (value == "inner") {
                handle->off();
            }
        });
        handle = e.on("test", [&](const std::string& value) { calls.push_back("b:" + value); });
        e.fire("test", std::string("outer"));
        e.fire("test", std::string("later"));
        check(calls == std::vector<std::string>{"a:outer", "a:inner", "a:later"},
            "a handler removed during a nested fire is called by neither fire (DEVIATION: upstream "
            "still calls it in both)");
    }
    {
        Emitter e;
        std::vector<std::string> calls;
        EventHandlePtr handle;
        e.on("test", [&] {
            calls.push_back("on");
            handle->off();
        });
        handle = e.once("test", [&] { calls.push_back("once"); });
        e.fire("test");
        e.fire("test");
        check(calls == std::vector<std::string>{"on", "on"},
            "a once handler removed during the fire is not called (DEVIATION: upstream calls it)");
    }

    std::cout << "a throwing handler\n";
    {
        Emitter e;
        std::vector<std::string> calls;
        e.on("test", [&] {
            calls.push_back("throw");
            throw std::runtime_error("listener failed");
        });
        e.on("test", [&] { calls.push_back("old"); });
        try {
            e.fire("test");
        } catch (const std::runtime_error&) {
        }
        e.off("test");
        e.on("test", [&] { calls.push_back("new"); });
        e.fire("test");
        check(calls == std::vector<std::string>{"throw", "new"},
            "after a handler throws, the next fire starts from the handlers then subscribed");
    }

    std::cout << "handler destroys emitter\n";
    {
        auto emitter = std::make_unique<Emitter>();
        std::vector<std::string> calls;
        emitter->on("test", [&] {
            calls.push_back("first");
            emitter.reset();
        });
        emitter->on("test", [&] { calls.push_back("second"); });
        const EventHandler* result = emitter->fire("test");
        check(result == nullptr && calls == std::vector<std::string>{"first"},
            "destroying the emitter inside a handler stops dispatch without touching freed memory");
    }

    std::cout << "a removed handler's captures outlive its call\n";
    {
        Emitter e;
        auto resource = std::make_shared<int>(7);
        const std::weak_ptr<int> watch = resource;
        EventHandlePtr handle;
        bool aliveAfterOff = false;
        handle = e.on("test", [&handle, &aliveAfterOff, watch, held = std::move(resource)] {
            handle->off();
            aliveAfterOff = !watch.expired() && *held == 7;
        });
        e.fire("test");
        check(aliveAfterOff, "a handler that removes itself still owns what it captured");
        check(watch.expired() && handle->removed(), "and releases it once the fire returns");
    }
    {
        Emitter e;
        auto resource = std::make_shared<int>(7);
        const std::weak_ptr<int> watch = resource;
        bool aliveAfterOff = false;
        e.on("test", [&e, &aliveAfterOff, watch, held = std::move(resource)] {
            e.off("test");
            aliveAfterOff = !watch.expired();
        });
        e.fire("test");
        check(aliveAfterOff && watch.expired(), "the same when it removes every handler of the event");
    }
    {
        Emitter e;
        auto resource = std::make_shared<int>(7);
        const std::weak_ptr<int> watch = resource;
        EventHandlePtr handle;
        bool aliveInNested = false;
        handle = e.on("outer", [&e, &aliveInNested, watch, held = std::move(resource)] {
            e.fire("inner");   // removes this handler while it is on the stack
            aliveInNested = !watch.expired() && *held == 7;
        });
        e.on("inner", [&handle] { handle->off(); });
        e.fire("outer");
        check(aliveInNested && watch.expired() && handle->removed(),
            "a handler removed by a nested fire keeps its captures until the outer fire returns");
    }
    {
        auto emitter = std::make_unique<Emitter>();
        auto resource = std::make_shared<int>(7);
        const std::weak_ptr<int> watch = resource;
        bool aliveAfterReset = false;
        emitter->on("test", [&emitter, &aliveAfterReset, watch, held = std::move(resource)] {
            emitter.reset();
            aliveAfterReset = !watch.expired();
        });
        emitter->fire("test");
        check(aliveAfterReset && watch.expired(),
            "a handler that destroys the emitter owns its captures until it returns");
    }
    {
        Emitter e;
        auto resource = std::make_shared<int>(7);
        const std::weak_ptr<int> watch = resource;
        EventHandlePtr handle;
        handle = e.on("test", [&handle, held = std::move(resource)] {
            handle->off();
            throw std::runtime_error("after self-removal");
        });
        bool threw = false;
        try {
            e.fire("test");
        } catch (const std::runtime_error&) {
            threw = true;
        }
        int later = 0;
        e.on("test", [&] { ++later; });
        e.fire("test");
        check(threw && watch.expired() && later == 1,
            "a throw after self-removal releases the captures and leaves the emitter usable");
    }

    return finish("event handler dispatch");
}
