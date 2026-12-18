// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2025
//
#include "eventHandler.h"

#include <cassert>

namespace visutwin::canvas
{
    EventCallbackIdentity EventHandler::identityOf(const HandleEventCallback& callback)
    {
        if (const auto* fn = callback.target<void (*)(const EventArgs&)>()) {
            return reinterpret_cast<EventCallbackIdentity>(*fn);
        }
        return nullptr;
    }

    void EventHandle::setRemoved(const bool value)
    {
        if (value) {
            _removed = true;
        }
    }

    void EventHandle::callback(const EventArgs& args) const
    {
        if (_callback) {
            _callback(args);
        }
    }

    void EventHandle::off()
    {
        if (_handler && !_removed) {
            _handler->offByHandle(this);
        }
    }

    EventHandle::EventHandle(EventHandler* handler, const std::string& name, HandleEventCallback callback, void* scope,
            bool once, EventCallbackIdentity identity): _handler(handler), _name(name), _callback(std::move(callback)),
            _scope(scope), _once(once), _removed(false), _identity(identity) {}

    EventHandler::~EventHandler()
    {
        for (auto& handle : _eventHandles) {
            if (handle) {
                handle->setRemoved(true);
                handle->_handler = nullptr;
                retireCallback(*handle);
            }
        }
        for (auto* guard = _activeDispatch; guard != nullptr; guard = guard->prev) {
            guard->alive = false;
        }
        _activeDispatch = nullptr;
    }

    EventHandlePtr EventHandler::on(const std::string& name, HandleEventCallback callback, void* scope)
    {
        const EventCallbackIdentity identity = identityOf(callback);
        return addCallback(name, std::move(callback), scope, false, identity);
    }

    EventHandlePtr EventHandler::once(const std::string& name, HandleEventCallback callback, void* scope)
    {
        const EventCallbackIdentity identity = identityOf(callback);
        return addCallback(name, std::move(callback), scope, true, identity);
    }

    EventHandlePtr EventHandler::addCallback(const std::string& name, HandleEventCallback callback, void* scope, bool once,
        EventCallbackIdentity identity)
    {
        if (_callbacks.find(name) == _callbacks.end()) {
            _callbacks[name] = std::vector<EventHandle*>();
        }

        auto evt = std::make_shared<EventHandle>(this, name, std::move(callback), scope, once, identity);
        _eventHandles.push_back(evt);

        _callbacks[name].push_back(evt.get());
        return evt;
    }

    EventHandler* EventHandler::off(const std::string& name, const HandleEventCallback& callback, void* scope)
    {
        const EventCallbackIdentity identity = identityOf(callback);
        // A non-empty std::function that is not a plain handler pointer finds nothing; it is a
        // caller's mistake, not a request to remove all.
        assert((!callback || identity) && "off(name, callback): this std::function cannot be compared; "
            "keep the EventHandlePtr that on() returned, or remove by scope");
        return removeCallbacks(name, identity, !callback, scope);
    }

    EventHandler* EventHandler::removeCallbacks(const std::string& name, const EventCallbackIdentity identity,
        const bool matchAll, void* scope)
    {
        auto removePredicate = [&](EventHandle* evt) {
            if (!evt) {
                return false;
            }

            if (scope && evt->_scope != scope) {
                return false;
            }

            if (matchAll) {
                return true;
            }

            return identity && evt->_identity == identity;
        };

        if (name.empty()) {
            for (auto& [_, callbacks] : _callbacks) {
                callbacks.erase(std::remove_if(callbacks.begin(), callbacks.end(),
                    [&](EventHandle* evt) {
                        if (removePredicate(evt)) {
                            evt->setRemoved(true);
                            evt->_handler = nullptr;
                            retireCallback(*evt);
                            _hasRemovedHandles = true;
                            return true;
                        }
                        return false;
                    }), callbacks.end());
            }

            for (auto it = _callbacks.begin(); it != _callbacks.end();) {
                if (it->second.empty()) {
                    it = _callbacks.erase(it);
                } else {
                    ++it;
                }
            }

            compactRemovedHandles();

            return this;
        }

        auto callbackIt = _callbacks.find(name);
        if (callbackIt == _callbacks.end()) {
            return this;
        }

        std::vector<EventHandle*>& callbacks = callbackIt->second;
        callbacks.erase(std::remove_if(callbacks.begin(), callbacks.end(),
            [&](EventHandle* evt) {
                if (removePredicate(evt)) {
                    evt->setRemoved(true);
                    evt->_handler = nullptr;
                    retireCallback(*evt);
                    _hasRemovedHandles = true;
                    return true;
                }
                return false;
            }), callbacks.end());

        if (callbacks.empty()) {
            _callbacks.erase(name);
        }

        compactRemovedHandles();

        return this;
    }

    EventHandler* EventHandler::offByHandle(EventHandle* handle)
    {
        if (!handle || handle->_removed) {
            return this;
        }

        const std::string& name = handle->_name;
        handle->setRemoved(true);
        handle->_handler = nullptr;
        retireCallback(*handle);
        _hasRemovedHandles = true;

        auto callbacksIt = _callbacks.find(name);
        if (callbacksIt == _callbacks.end()) {
            return this;
        }

        std::vector<EventHandle*>& callbacks = callbacksIt->second;
        callbacks.erase(std::remove(callbacks.begin(), callbacks.end(), handle), callbacks.end());

        if (callbacks.empty()) {
            _callbacks.erase(name);
        }

        compactRemovedHandles();

        return this;
    }

    bool EventHandler::hasEvent(const std::string& name) const
    {
        auto it = _callbacks.find(name);
        return it != _callbacks.end() && !it->second.empty();
    }

    void EventHandler::initEventHandler()
    {
        for (auto& [_, handles] : _callbacks) {
            for (auto* handle : handles) {
                if (handle) {
                    handle->setRemoved(true);
                    handle->_handler = nullptr;
                    retireCallback(*handle);
                    _hasRemovedHandles = true;
                }
            }
        }
        _callbacks.clear();
        compactRemovedHandles();
    }

    void EventHandler::retireCallback(EventHandle& handle)
    {
        if (!handle._callback) {
            return;
        }
        // It may be the callback now running (one that removes itself, or destroys the emitter):
        // the outermost fire() keeps it, and what it captured, until that fire() returns.
        if (DispatchGuard* guard = _activeDispatch) {
            while (guard->prev) {
                guard = guard->prev;
            }
            guard->retired.push_back(std::move(handle._callback));
        }
        handle._callback = nullptr;
    }

    void EventHandler::compactRemovedHandles()
    {
        // Released only with no fire() on the stack: the snapshots those loops read
        // may still hold removed handles.
        if (_dispatchDepth > 0 || !_hasRemovedHandles) {
            return;
        }

        _eventHandles.erase(std::remove_if(_eventHandles.begin(), _eventHandles.end(),
            [](const std::shared_ptr<EventHandle>& handle) {
                return !handle || handle->removed();
            }), _eventHandles.end());
        _hasRemovedHandles = false;
    }
}
