// EventManager.cpp
#include "NOWAPrecompiled.h"
#include "EventManager.h"
#include "AppStateManager.h"
#include "Core.h"
#include "ProcessManager.h"

// Diagnostic (Lax 2026-12-07, Level39 slower in NOWA-Design than in the game): counts every event that is triggered (synchronous, the listeners
// run inside the caller, e.g. inside a Lua update) or dispatched from the queue, per event name and sender (file:line), with the listener
// count and the time spent in the listeners. Logged once per second as [EVENT-DIAG]. Logic thread only. Comment out to switch it off.
// #define NOWA_EVENT_DIAG

#ifdef NOWA_EVENT_DIAG
#include <algorithm>
#include <chrono>
#include <map>
#include <tuple>

namespace
{
    struct EventDiagEntry
    {
        unsigned int count = 0;
        unsigned int listenerCalls = 0;
        double ms = 0.0;
    };

    // (queued?, event name, sender file, sender line) -> statistics
    typedef std::tuple<bool, const char*, const char*, unsigned int> EventDiagKey;

    struct EventDiag
    {
        std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
        std::map<EventDiagKey, EventDiagEntry> entries;
    };

    EventDiag g_eventDiag;

    void eventDiagAdd(bool queued, const NOWA::EventDataPtr& event, const std::source_location& location, size_t listenerCount, double ms)
    {
        if (nullptr == NOWA::AppStateManager::getSingletonPtr() || false == NOWA::AppStateManager::getSingletonPtr()->isLogicThread())
        {
            return;
        }
        EventDiagEntry& entry = g_eventDiag.entries[EventDiagKey(queued, event->getName(), location.file_name(), static_cast<unsigned int>(location.line()))];
        entry.count++;
        entry.listenerCalls += static_cast<unsigned int>(listenerCount);
        entry.ms += ms;
    }

    void eventDiagReport(void)
    {
        if (nullptr == NOWA::AppStateManager::getSingletonPtr() || false == NOWA::AppStateManager::getSingletonPtr()->isLogicThread())
        {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - g_eventDiag.windowStart < std::chrono::seconds(1))
        {
            return;
        }

        std::vector<std::pair<EventDiagKey, EventDiagEntry>> sorted(g_eventDiag.entries.cbegin(), g_eventDiag.entries.cend());
        std::sort(sorted.begin(), sorted.end(),
            [](const auto& a, const auto& b)
            {
                return a.second.ms > b.second.ms;
            });

        unsigned int totalCount = 0;
        double totalMs = 0.0;
        for (const auto& entry : sorted)
        {
            totalCount += entry.second.count;
            totalMs += entry.second.ms;
        }

        if (totalCount > 0)
        {
            Ogre::String line = "[EVENT-DIAG] last second: events=" + Ogre::StringConverter::toString(totalCount) + " listener time=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(totalMs)) + "ms top:";
            const size_t topCount = std::min(static_cast<size_t>(15), sorted.size());
            for (size_t i = 0; i < topCount; i++)
            {
                const EventDiagKey& key = sorted[i].first;
                const EventDiagEntry& entry = sorted[i].second;
                Ogre::String file = (nullptr != std::get<2>(key)) ? Ogre::String(std::get<2>(key)) : Ogre::String("?");
                const size_t slash = file.find_last_of("/\\");
                if (Ogre::String::npos != slash)
                {
                    file = file.substr(slash + 1);
                }
                line += Ogre::String(" ") + (true == std::get<0>(key) ? "queued " : "trigger ") + (nullptr != std::get<1>(key) ? std::get<1>(key) : "?") + " from " + file + ":" + Ogre::StringConverter::toString(std::get<3>(key)) + " x" +
                        Ogre::StringConverter::toString(entry.count) + " listeners=" + Ogre::StringConverter::toString(entry.listenerCalls) + " " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(entry.ms)) + "ms;";
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, line);
        }

        g_eventDiag.entries.clear();
        g_eventDiag.windowStart = now;
    }
}
#endif

namespace NOWA
{
    namespace
    {
        typedef std::shared_ptr<const std::vector<EventListenerDelegate>> DelayedListenerListPtr;

        class TriggerDelayedProcess : public Process
        {
        public:
            // Only holds the immutable listener snapshot of this event type (no copy of the whole listener map)
            explicit TriggerDelayedProcess(const EventDataPtr& event, const DelayedListenerListPtr& listeners, Ogre::Real timeToDelaySec) : event(event), listeners(listeners), timeToDelaySec(timeToDelaySec), timeDelayedSoFar(0)
            {
            }

        protected:
            virtual void onUpdate(float dt) override
            {
                this->timeDelayedSoFar += dt;
                if (this->timeDelayedSoFar >= timeToDelaySec)
                {
                    if (nullptr != this->listeners)
                    {
                        for (auto it = this->listeners->cbegin(); it != this->listeners->cend(); ++it)
                        {
                            try
                            {
                                (*it)(event); // call the delegate
                            }
                            catch (const std::exception& e)
                            {
                                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[EventManager] Exception in delayed trigger: " + Ogre::String(e.what()));
                            }
                        }
                    }
                    this->succeed();
                }
            }

        private:
            Ogre::Real timeToDelaySec;
            Ogre::Real timeDelayedSoFar;
            EventDataPtr event;
            DelayedListenerListPtr listeners;
        };
    }

    GenericObjectFactory<EventData, EventType> eventFactory;

    EventManager::EventManager(const Ogre::String& appStateName) : appStateName(appStateName), listenerVersion(0), logicCacheVersion(~0ull) // Forces a cache build on first dispatch
    {
    }

    EventManager::~EventManager()
    {
    }

    bool EventManager::addListener(const EventListenerDelegate& eventDelegate, const EventType& type)
    {
        std::lock_guard<std::mutex> lock(this->listenerMutex);

        EventListenerListPtr& currentList = this->eventListeners[type]; // this will find or create the entry
        if (nullptr != currentList)
        {
            for (auto it = currentList->cbegin(); it != currentList->cend(); ++it)
            {
                if (eventDelegate == (*it))
                {
                    // WARNING("Attempting to double-register a delegate");
                    return false;
                }
            }
        }

        // Copy-on-write: Build a new list, a running dispatch keeps iterating its old snapshot safely
        std::shared_ptr<EventListenerList> newList = (nullptr != currentList) ? std::make_shared<EventListenerList>(*currentList) : std::make_shared<EventListenerList>();
        newList->push_back(eventDelegate);
        currentList = newList;

        this->listenerVersion.fetch_add(1, std::memory_order_release);
        return true;
    }

    bool EventManager::removeListener(const EventListenerDelegate& eventDelegate, const EventType& type)
    {
        std::lock_guard<std::mutex> lock(this->listenerMutex);

        auto findIt = this->eventListeners.find(type);
        if (findIt == this->eventListeners.end() || nullptr == findIt->second)
        {
            return false;
        }

        const EventListenerList& currentList = *findIt->second;
        for (size_t i = 0; i < currentList.size(); ++i)
        {
            if (eventDelegate == currentList[i])
            {
                if (1 == currentList.size())
                {
                    // Last listener of this type, remove the whole entry so the map stays small
                    this->eventListeners.erase(findIt);
                }
                else
                {
                    // Copy-on-write: Build a new list without this delegate
                    std::shared_ptr<EventListenerList> newList = std::make_shared<EventListenerList>();
                    newList->reserve(currentList.size() - 1);
                    for (size_t j = 0; j < currentList.size(); ++j)
                    {
                        if (j != i)
                        {
                            newList->push_back(currentList[j]);
                        }
                    }
                    findIt->second = newList;
                }

                this->listenerVersion.fetch_add(1, std::memory_order_release);
                // No need continue because it should be impossible for the same delegate function to be registered for the same event more than once
                return true;
            }
        }

        return false;
    }

    EventManager::EventListenerListPtr EventManager::getListenerSnapshot(const EventType& type)
    {
        AppStateManager* appStateManager = AppStateManager::getSingletonPtr();
        if (nullptr != appStateManager && true == appStateManager->isLogicThread())
        {
            // Hot path: Lock-free, just an atomic load and a map lookup in the logic thread owned cache
            const unsigned long long currentVersion = this->listenerVersion.load(std::memory_order_acquire);
            if (currentVersion != this->logicCacheVersion)
            {
                // Rare: Listeners changed since the last dispatch, refresh the cache (only shared_ptr copies)
                std::lock_guard<std::mutex> lock(this->listenerMutex);
                this->logicListenerCache = this->eventListeners;
                this->logicCacheVersion = this->listenerVersion.load(std::memory_order_relaxed);
            }

            auto findIt = this->logicListenerCache.find(type);
            if (findIt != this->logicListenerCache.end())
            {
                return findIt->second;
            }
            return nullptr;
        }

        // Fallback for any other thread (should not happen): Short lock, only a refcount increment
        std::lock_guard<std::mutex> lock(this->listenerMutex);
        auto findIt = this->eventListeners.find(type);
        if (findIt != this->eventListeners.end())
        {
            return findIt->second;
        }
        return nullptr;
    }

    bool EventManager::triggerEvent(const EventDataPtr& event, Ogre::Real delaySec, std::source_location location)
    {
        // CRITICAL: triggerEvent must only be called from the main/logic thread
        // because listeners execute on the calling thread
        assert(AppStateManager::getSingletonPtr()->isLogicThread() && "triggerEvent() must be called from the main/logic thread! Use queueEvent() from other threads.");

        if (nullptr == event)
        {
            return false;
        }

        // Attach call-site info to the event itself so you can inspect it in the debugger
        // or log it from any listener without changing any other code.
        auto* base = dynamic_cast<BaseEventData*>(event.get());
        if (nullptr != base)
        {
            // No string building per event, see BaseEventData::getSenderInfo()
            base->senderLocation = location;
            base->senderKind = "[triggerEvent]";
        }

        bool processed = false;

        // Immutable snapshot, stays valid even if a listener adds or removes listeners while being called
        EventListenerListPtr listeners = this->getListenerSnapshot(event->getEventType());

        if (0.0f == delaySec)
        {
#ifdef NOWA_EVENT_DIAG
            const auto diagStart = std::chrono::steady_clock::now();
#endif
            if (nullptr != listeners)
            {
                for (auto it = listeners->cbegin(); it != listeners->cend(); ++it)
                {
                    try
                    {
                        // Ogre::LogManager::getSingleton().logMessage(Ogre::LML_TRIVIAL, "[EventManager] Sending Event: " + Ogre::String(event->getName()));
                        (*it)(event); // call the delegate
                        processed = true;
                    }
                    catch (const std::exception& e)
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[EventManager] Exception in triggerEvent for event '" + Ogre::String(event->getName()) + "': " + Ogre::String(e.what()));
                    }
                }
            }
#ifdef NOWA_EVENT_DIAG
            eventDiagAdd(false, event, location, (nullptr != listeners) ? listeners->size() : 0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagStart).count());
#endif
        }
        else
        {
            NOWA::ProcessPtr triggerDelayedProcess(new TriggerDelayedProcess(event, listeners, delaySec));
            NOWA::ProcessManager::getInstance()->attachProcess(triggerDelayedProcess);
            processed = true;
        }

        return processed;
    }

    bool EventManager::queueEvent(const EventDataPtr& event, std::source_location location)
    {
        // Make sure the event is valid
        if (nullptr == event)
        {
            return false;
        }

        // Attach call-site info to the event itself so you can inspect it in the debugger
        // or log it from any listener without changing any other code.
        auto* base = dynamic_cast<BaseEventData*>(event.get());
        if (nullptr != base)
        {
            // No string building per event, see BaseEventData::getSenderInfo()
            base->senderLocation = location;
            base->senderKind = "[queueEvent]";
        }

        // Thread-safe enqueue - can be called from any thread (render or main)
        this->eventQueue.enqueue(event);
        // Ogre::LogManager::getSingleton().logMessage(Ogre::LML_TRIVIAL, "[EventManager] Successfully queued event: " + Ogre::String(event->getName()));
        return true;
    }

    bool EventManager::abortEvent(const EventType& inType, bool allOfType, std::source_location location)
    {
        // Note: With lock-free queue, we must dequeue all events, filter, and re-enqueue
        // This is less efficient than the original double-buffer approach, but maintains API compatibility

        bool success = false;
        std::vector<EventDataPtr> tempEvents;

        // Dequeue all events
        EventDataPtr event;
        while (this->eventQueue.try_dequeue(event))
        {
            if (event->getEventType() == inType)
            {
                success = true;
                if (!allOfType)
                {
                    // Found one, re-enqueue the rest
                    break;
                }
                // If allOfType, don't re-enqueue this event (effectively removing it)
            }
            else
            {
                // Keep this event
                tempEvents.push_back(event);
            }
        }

        // Continue dequeueing remaining events if we broke early
        if (success && !allOfType)
        {
            while (this->eventQueue.try_dequeue(event))
            {
                tempEvents.push_back(event);

                // Attach call-site info to the event itself so you can inspect it in the debugger
                // or log it from any listener without changing any other code.
                auto* base = dynamic_cast<BaseEventData*>(event.get());
                if (nullptr != base)
                {
                    // No string building per event, see BaseEventData::getSenderInfo()
                    base->senderLocation = location;
                    base->senderKind = "[abortEvent]";
                }
            }
        }

        // Re-enqueue all kept events
        for (const auto& evt : tempEvents)
        {
            this->eventQueue.enqueue(evt);
        }

        return success;
    }

    bool EventManager::hasEvent(const EventType& type)
    {
        // Note: With lock-free queue, we must dequeue all events and re-enqueue them
        // This is less efficient than the original approach, but maintains API compatibility

        bool found = false;
        std::vector<EventDataPtr> tempEvents;

        // Dequeue all events, checking for the type
        EventDataPtr event;
        while (this->eventQueue.try_dequeue(event))
        {
            tempEvents.push_back(event);
            if (event->getEventType() == type)
            {
                found = true;
            }
        }

        // Re-enqueue all events
        for (const auto& evt : tempEvents)
        {
            this->eventQueue.enqueue(evt);
        }

        return found;
    }

    bool EventManager::update(unsigned long maxMillis)
    {
#ifdef NOWA_EVENT_DIAG
        eventDiagReport();
#endif
        unsigned long currMs = Core::getSingletonPtr()->getOgreTimer()->getMilliseconds();
        unsigned long maxMs = ((maxMillis == EventManager::kINFINITE) ? (EventManager::kINFINITE) : (currMs + maxMillis));

        EventDataPtr event;
        bool processedAll = true;

        // Process events from the lock-free queue
        while (this->eventQueue.try_dequeue(event))
        {
            if (!event)
            {
                continue;
            }

            const EventType& eventType = event->getEventType();

            // Immutable snapshot, no list copy, no lock on the logic thread
            EventListenerListPtr listeners = this->getListenerSnapshot(eventType);
#ifdef NOWA_EVENT_DIAG
            const auto diagStart = std::chrono::steady_clock::now();
#endif

            if (nullptr != listeners)
            {
                for (auto it = listeners->cbegin(); it != listeners->cend(); ++it)
                {
                    try
                    {
                        (*it)(event);
                    }
                    catch (const std::exception& e)
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[EventManager] Exception in update for event '" + Ogre::String(event->getName()) + "': " + Ogre::String(e.what()));
                    }
                }
            }
#ifdef NOWA_EVENT_DIAG
            {
                const auto* base = dynamic_cast<const BaseEventData*>(event.get());
                eventDiagAdd(true, event, (nullptr != base) ? base->senderLocation : std::source_location(), (nullptr != listeners) ? listeners->size() : 0,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagStart).count());
            }
#endif

            // Check to see if time ran out
            currMs = Core::getSingletonPtr()->getOgreTimer()->getMilliseconds();
            if (maxMillis != EventManager::kINFINITE && currMs >= maxMs)
            {
                // Time limit reached - there may be more events in the queue
                processedAll = false;
                // Ogre::LogManager::getSingleton().logMessage(Ogre::LML_TRIVIAL, "[EventManager] Aborting event processing; time ran out");
                break;
            }
        }

        return processedAll;
    }

    void EventManager::clearEvents(void)
    {
        // Drain the lock-free queue
        EventDataPtr dummy;
        while (this->eventQueue.try_dequeue(dummy))
        {
            // Just dequeue and discard
        }
    }

}; // namespace end