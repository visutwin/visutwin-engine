// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2025
//
#pragma once
#include <algorithm>
#include <any>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace visutwin::canvas
{
    using EventArgs = std::vector<std::any>;
    using HandleEventCallback = std::function<void(const EventArgs&)>;

    /// What off(name, callback) compares, since a std::function cannot be: the function a
    /// callback was made from. Every function pointer converts to it and back unchanged.
    using EventCallbackIdentity = void (*)();

    /// A function pointer, a function, or a captureless lambda.
    template<typename Fn>
    concept ComparableEventCallback = requires(Fn& fn) { +fn; } &&
        std::is_pointer_v<decltype(+std::declval<Fn&>())> &&
        std::is_function_v<std::remove_pointer_t<decltype(+std::declval<Fn&>())>>;

    class EventHandler;

    class EventHandle
    {
    public:
        EventHandle(EventHandler* handler, const std::string& name, HandleEventCallback callback, void* scope = nullptr,
            bool once = false, EventCallbackIdentity identity = nullptr);

        void callback(const EventArgs& args) const;

        void off();

        void setRemoved(bool value);

        [[nodiscard]] bool removed() const { return _removed; }

    private:
        friend class EventHandler;

        EventHandler* _handler;

        std::string _name;

        HandleEventCallback _callback;

        void* _scope;

        bool _once;

        bool _removed;

        // Null when made from something that cannot be compared (a capturing lambda, a std::function).
        EventCallbackIdentity _identity;
    };

    // The handler holds a reference while subscribed; a retained copy stays valid after removal
    // (off() is then a no-op).
    using EventHandlePtr = std::shared_ptr<EventHandle>;

    /**
     * Abstract base class that implements functionality for event handling
     */
    class EventHandler
    {
    public:
        // Detaches every handle, so a retained EventHandlePtr stays safe after the emitter dies.
        virtual ~EventHandler();

        EventHandler() = default;
        // Not copyable or movable: every handle it gave out points back at this object.
        EventHandler(const EventHandler&) = delete;
        EventHandler& operator=(const EventHandler&) = delete;

        EventHandlePtr on(const std::string& name, HandleEventCallback callback, void* scope = nullptr);
        EventHandlePtr once(const std::string& name, HandleEventCallback callback, void* scope = nullptr);

        template<typename Callback>
        EventHandlePtr on(const std::string& name, Callback&& callback, void* scope = nullptr)
            requires(!std::is_same_v<std::decay_t<Callback>, HandleEventCallback>)
        {
            const EventCallbackIdentity identity = identityOf(callback);
            return addCallback(name, adaptCallback(std::forward<Callback>(callback)), scope, false, identity);
        }

        template<typename Callback>
        EventHandlePtr once(const std::string& name, Callback&& callback, void* scope = nullptr)
            requires(!std::is_same_v<std::decay_t<Callback>, HandleEventCallback>)
        {
            const EventCallbackIdentity identity = identityOf(callback);
            return addCallback(name, adaptCallback(std::forward<Callback>(callback)), scope, true, identity);
        }

        /**
         * An empty name removes from every event; an empty callback removes every callback (within
         * `scope` when given). A non-empty HandleEventCallback can name only a plain
         * `void(*)(const EventArgs&)`; any other identifies nothing (a debug build asserts).
         */
        EventHandler* off(const std::string& name = "", const HandleEventCallback& callback = HandleEventCallback(),
                          void* scope = nullptr);
        EventHandler* offByHandle(EventHandle* handle);

        /// Matches by function identity: the same function pointer or the same captureless lambda
        /// OBJECT (two alike lambda expressions are two functions).
        template<typename Callback>
        EventHandler* off(const std::string& name, Callback&& callback, void* scope = nullptr)
            requires(!std::is_same_v<std::decay_t<Callback>, HandleEventCallback>)
        {
            static_assert(ComparableEventCallback<std::decay_t<Callback>>,
                "off(name, callback) can only find a callback made from a function pointer or a captureless lambda. "
                "Keep the EventHandlePtr that on() returned and call off() on it, or subscribe with a scope and "
                "call off(name, HandleEventCallback(), scope).");
            return removeCallbacks(name, identityOf(callback), false, scope);
        }

        void initEventHandler();

        template<typename... Args>
        EventHandler* fire(const std::string& name, Args&&... args);

        [[nodiscard]] bool hasEvent(const std::string& name) const;

    protected:
        EventHandlePtr addCallback(const std::string& name, HandleEventCallback callback, void* scope = nullptr,
            bool once = false, EventCallbackIdentity identity = nullptr);

    private:
        void compactRemovedHandles();

        /// A null `name` / `scope` matches any; without `matchAll`, only callbacks whose identity
        /// is `identity` (a null identity removes nothing).
        EventHandler* removeCallbacks(const std::string& name, EventCallbackIdentity identity, bool matchAll,
            void* scope);

        static EventCallbackIdentity identityOf(const HandleEventCallback& callback);

        // Constrained away from HandleEventCallback: a non-const std::function would bind here
        // better than to the const& overload and come back with no identity.
        template<typename Callback>
        static EventCallbackIdentity identityOf(Callback& callback)
            requires(!std::is_same_v<std::decay_t<Callback>, HandleEventCallback>)
        {
            if constexpr (ComparableEventCallback<std::decay_t<Callback>>) {
                return reinterpret_cast<EventCallbackIdentity>(+callback);
            } else {
                return nullptr;
            }
        }

        template<typename T>
        struct function_traits;

        template<typename R, typename... FnArgs>
        struct function_traits<R(*)(FnArgs...)>
        {
            using args_tuple = std::tuple<FnArgs...>;
            static constexpr size_t arity = sizeof...(FnArgs);
        };

        template<typename R, typename... FnArgs>
        struct function_traits<std::function<R(FnArgs...)>>
        {
            using args_tuple = std::tuple<FnArgs...>;
            static constexpr size_t arity = sizeof...(FnArgs);
        };

        template<typename C, typename R, typename... FnArgs>
        struct function_traits<R(C::*)(FnArgs...) const>
        {
            using args_tuple = std::tuple<FnArgs...>;
            static constexpr size_t arity = sizeof...(FnArgs);
        };

        template<typename C, typename R, typename... FnArgs>
        struct function_traits<R(C::*)(FnArgs...)>
        {
            using args_tuple = std::tuple<FnArgs...>;
            static constexpr size_t arity = sizeof...(FnArgs);
        };

        template<typename F>
        struct function_traits : function_traits<decltype(&F::operator())> {};

        template<typename Arg>
        static bool canReadArg(const std::any& value)
        {
            using Value = std::remove_cvref_t<Arg>;
            return std::any_cast<Value>(&value) != nullptr;
        }

        template<typename Arg>
        static decltype(auto) readArg(const std::any& value)
        {
            using Value = std::remove_cvref_t<Arg>;
            static_assert(!std::is_lvalue_reference_v<Arg> || std::is_const_v<std::remove_reference_t<Arg>>,
                "Event callback args cannot be non-const lvalue references.");

            const auto* ptr = std::any_cast<Value>(&value);
            if constexpr (std::is_reference_v<Arg>) {
                return static_cast<const Value&>(*ptr);
            } else {
                return static_cast<Value>(*ptr);
            }
        }

        template<typename Tuple, typename Callback, size_t... I>
        static bool invokeTuple(Callback& callback, const EventArgs& args, std::index_sequence<I...>)
        {
            if (args.size() < sizeof...(I)) {
                return false;
            }

            if (!(canReadArg<std::tuple_element_t<I, Tuple>>(args[I]) && ...)) {
                return false;
            }

            callback(readArg<std::tuple_element_t<I, Tuple>>(args[I])...);
            return true;
        }

        template<typename Callback>
        static HandleEventCallback adaptCallback(Callback&& callback)
        {
            using Fn = std::decay_t<Callback>;
            static_assert(std::is_invocable_v<Fn, const EventArgs&> || std::is_invocable_v<Fn> ||
                          (function_traits<Fn>::arity > 0),
                          "Event callback must be invocable as fn(), fn(const EventArgs&) or fn(arg0, ...).");

            if constexpr (std::is_invocable_v<Callback, const EventArgs&>) {
                return [fn = std::forward<Callback>(callback)](const EventArgs& args) mutable {
                    fn(args);
                };
            } else if constexpr (std::is_invocable_v<Callback>) {
                return [fn = std::forward<Callback>(callback)](const EventArgs&) mutable {
                    fn();
                };
            } else {
                using Traits = function_traits<Fn>;
                using Tuple = typename Traits::args_tuple;
                return [fn = std::forward<Callback>(callback)](const EventArgs& args) mutable {
                    (void)invokeTuple<Tuple>(fn, args, std::make_index_sequence<Traits::arity>{});
                };
            }
        }

        std::unordered_map<std::string, std::vector<EventHandle*>> _callbacks;

        // The lists currently being dispatched.
        std::unordered_map<std::string, std::vector<EventHandle*>> _callbackActive;

        // Removed handles are released only by compactRemovedHandles() once no fire() is on the stack.
        std::vector<std::shared_ptr<EventHandle>> _eventHandles;

        // fire() frames on the stack; compaction mid-dispatch would leave dangling pointers.
        int _dispatchDepth = 0;
    };

    template<typename... Args>
    EventHandler* EventHandler::fire(const std::string& name, Args&&... args)
    {
        if (name.empty()) {
            return this;
        }

        auto callbacksIt = _callbacks.find(name);
        if (callbacksIt == _callbacks.end()) {
            return this;
        }

        std::vector<EventHandle*>* callbacks = nullptr;
        // Local, not static: a nested fire() must not clobber the list an outer frame iterates.
        std::vector<EventHandle*> clonedCallbacks;
        std::vector<EventHandle*>& callbacksInitial = callbacksIt->second;

        bool ownsActiveEntry = false;
        auto activeIt = _callbackActive.find(name);
        if (activeIt == _callbackActive.end()) {
            _callbackActive[name] = callbacksInitial;
            ownsActiveEntry = true;
        } else if (activeIt->second != callbacksInitial) {
            // The active list was modified during a dispatch: iterate a clone.
            clonedCallbacks = callbacksInitial;
            callbacks = &clonedCallbacks;
        }
        // else: a reentrant fire of the same, unmodified list shares the active entry, which only
        // its creator (ownsActiveEntry) may erase.

        std::vector<EventHandle*>& activeCallbacks = callbacks ? *callbacks : _callbackActive[name];
        EventArgs eventArgs;
        eventArgs.reserve(sizeof...(Args));
        (eventArgs.emplace_back(std::forward<Args>(args)), ...);

        // Unwinds even when a callback throws: a raised depth would stop compaction for good, and a
        // stale active entry would be iterated by every later fire.
        struct DispatchScope
        {
            EventHandler& handler;
            const std::string& name;
            bool ownsActiveEntry;
            ~DispatchScope()
            {
                --handler._dispatchDepth;
                if (ownsActiveEntry) {
                    handler._callbackActive.erase(name);
                }
                handler.compactRemovedHandles();   // no-op unless this was the outermost fire()
            }
        };
        ++_dispatchDepth;
        const DispatchScope scope{*this, name, ownsActiveEntry};

        for (size_t i = 0; i < activeCallbacks.size(); i++) {
            EventHandle* evt = activeCallbacks[i];
            // DEVIATION: a handle removed during this dispatch is skipped (upstream still calls
            // it): its owner may already be destroyed.
            if (!evt || !evt->_callback || evt->_removed) {
                continue;
            }

            if (evt->_once) {
                // Removed BEFORE it is called, so a re-fire or a throw cannot call it twice.
                const HandleEventCallback callback = evt->_callback;
                offByHandle(evt);
                callback(eventArgs);
                continue;
            }

            evt->callback(eventArgs);
        }

        return this;
    }
}
