/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/audio_path.h"
#include "core/utils.h"

/*
 * Routes live in a fixed table and refer to each other by slot. The radios
 * open a handful of paths at once (beeps, voice prompts, RX and TX audio), so
 * a small table holds them all.
 */
static constexpr size_t MAX_ROUTES = 16;

/**
 * \internal
 * An audio path with source, destination and priority, and the routes it
 * suspended or is suspended by.
 */
struct Route {
    pathId id;            ///< Path ID, 0 for a free slot
    uint16_t suspendList; ///< Slots of the paths this one suspended
    uint16_t suspendedBy; ///< Slots of the paths which suspended this one
    int8_t source;        ///< Source endpoint of the path
    int8_t destination;   ///< Destination endpoint of the path
    int8_t priority;      ///< Path priority level
};

static struct Route routes[MAX_ROUTES];
static pathId pathCounter = 1; // Counter for path ID generation

/**
 * Connect the endpoints of a route.
 *
 * @param route: route to open.
 */
static void openRoute(const struct Route *route)
{
    audio_connect((enum AudioSource)route->source,
                  (enum AudioSink)route->destination);
}

/**
 * Disconnect the endpoints of a route.
 *
 * @param route: route to close.
 */
static void closeRoute(const struct Route *route)
{
    audio_disconnect((enum AudioSource)route->source,
                     (enum AudioSink)route->destination);
}

/**
 * Find the slot of a path.
 *
 * @param id: path ID.
 * @return the route of the path, or nullptr if it is not open.
 */
static struct Route *findRoute(const pathId id)
{
    if (id <= 0)
        return nullptr;

    for (size_t i = 0; i < ARRAY_SIZE(routes); i++) {
        if (routes[i].id == id)
            return &routes[i];
    }

    return nullptr;
}

pathId audioPath_request(enum AudioSource source, enum AudioSink sink,
                         enum AudioPriority prio)
{
    struct Route *newRoute = nullptr;
    uint16_t toSuspend = 0;

    // Check if this new path can be activated, otherwise return -1
    for (size_t i = 0; i < ARRAY_SIZE(routes); i++) {
        const struct Route *route = &routes[i];

        if (route->id == 0) {
            if (newRoute == nullptr)
                newRoute = &routes[i];

            continue;
        }

        // Only the active paths compete with the new one
        if (route->suspendedBy != 0)
            continue;

        if (audio_checkPathCompatibility(source, sink,
                                         (enum AudioSource)route->source,
                                         (enum AudioSink)route->destination))
            continue;

        // Not compatible where active one has higher priority
        if (route->priority >= (int8_t)prio)
            return -1;

        // Active path has lower priority than this new one
        toSuspend |= (1u << i);
    }

    if (newRoute == nullptr)
        return -1;

    const size_t newSlot = newRoute - routes;
    newRoute->id = pathCounter;
    newRoute->suspendList = toSuspend;
    newRoute->suspendedBy = 0;
    newRoute->source = (int8_t)source;
    newRoute->destination = (int8_t)sink;
    newRoute->priority = (int8_t)prio;
    pathCounter += 1;

    // Suspend the active paths in the way and close them, to free resources
    // for the new path.
    for (size_t i = 0; i < ARRAY_SIZE(routes); i++) {
        if ((toSuspend & (1u << i)) == 0)
            continue;

        routes[i].suspendedBy |= (1u << newSlot);
        closeRoute(&routes[i]);
    }

    openRoute(newRoute);

    return newRoute->id;
}

pathInfo_t audioPath_getInfo(const pathId id)
{
    pathInfo_t info = { 0, 0, 0, 0 };

    const struct Route *route = findRoute(id);
    if (route == nullptr) {
        info.status = PATH_CLOSED;
        return info;
    }

    info.source = route->source;
    info.sink = route->destination;
    info.prio = route->priority;
    info.status = (route->suspendedBy == 0) ? PATH_OPEN : PATH_SUSPENDED;

    return info;
}

enum PathStatus audioPath_getStatus(const pathId id)
{
    const struct Route *route = findRoute(id);

    if (route == nullptr)
        return PATH_CLOSED;

    if (route->suspendedBy == 0)
        return PATH_OPEN;

    return PATH_SUSPENDED;
}

void audioPath_release(const pathId id)
{
    struct Route *route = findRoute(id);
    if (route == nullptr)
        return;

    const uint16_t slotBit = 1u << (route - routes);
    const uint16_t suspendList = route->suspendList;
    const uint16_t suspendedBy = route->suspendedBy;

    // If path is active, close it
    if (suspendedBy == 0)
        closeRoute(route);

    route->id = 0;

    /*
     * For each path that suspended the one to be removed:
     * - remove the ID from its suspend list.
     * - add to its suspend list the paths suspended by the one being removed.
     */
    for (size_t i = 0; i < ARRAY_SIZE(routes); i++) {
        if ((suspendedBy & (1u << i)) == 0)
            continue;

        routes[i].suspendList &= ~slotBit;
        routes[i].suspendList |= suspendList;
    }

    /*
     * For each path suspended by the one to be removed:
     * - remove the ID from their suspended-by list.
     * - add to their suspended-by list the paths which suspended the one being
     *   removed.
     * - if the path to be removed was not suspended by any other path, resume
     *   the path.
     */
    for (size_t i = 0; i < ARRAY_SIZE(routes); i++) {
        if ((suspendList & (1u << i)) == 0)
            continue;

        routes[i].suspendedBy &= ~slotBit;
        routes[i].suspendedBy |= suspendedBy;

        // This path can be started again
        if (routes[i].suspendedBy == 0)
            openRoute(&routes[i]);
    }
}
