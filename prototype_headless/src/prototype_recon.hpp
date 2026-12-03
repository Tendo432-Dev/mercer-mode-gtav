/*
 * prototype_recon.cpp
 * -----------------------------------------------------------------------------
 * Runtime reconnaissance helpers.
 *
 * Given a namespaced class name recovered from the engine's RTTI (e.g.
 * "proto::CharacterPedBehaviour"), this locates the class's vtable(s) through
 * the MSVC RTTI structures and then finds live instances of the class in the
 * process's private memory. That turns a *candidate type* into actual live
 * object addresses to inspect, without guessing offsets.
 *
 * Everything is read through VirtualQuery-validated regions only, so a wrong
 * hypothesis cannot fault the game.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace bridge {
namespace recon {

// One live object found by the multi-class scan.
struct Instance {
    std::string cls;
    std::uintptr_t object = 0;
    std::uintptr_t vtable = 0;
};

// Resolves a namespaced class name (proto::Foo, engine::Bar) to vtable
// addresses inside the engine image.
std::vector<std::uintptr_t> findVtables(std::uintptr_t imageBase,
                                        std::uintptr_t imageEnd,
                                        const std::string& namespacedClass);

// Scans committed private memory for objects whose first dword is one of the
// given vtables. Returns instance object addresses (capped).
std::vector<std::uintptr_t> findInstances(const std::vector<std::uintptr_t>& vtables,
                                          std::size_t maxInstances);

// Single pass over private memory matching any of the (vtable -> class) pairs.
// Far cheaper than one pass per class and lets us tally classes together.
std::vector<Instance> findInstancesNamed(
    const std::vector<std::pair<std::uintptr_t, std::string>>& vtables,
    std::size_t maxInstances);

// Logs a short hex dump of an object plus any plausible float triples.
void logInstance(const char* label, std::uintptr_t object);

// Reverse RTTI: given a vtable pointer, returns the decorated class name (e.g.
// ".?AVCharacterPedBehaviour@proto@@") or empty on failure.
std::string classNameFromVtable(std::uintptr_t imageBase, std::uintptr_t imageEnd,
                                std::uintptr_t vtable);

// Scans [start,start+size) and logs every dword that is a valid vtable, with the
// class it belongs to. Used to identify the parent object of embedded behaviours.
void dumpVtables(std::uintptr_t imageBase, std::uintptr_t imageEnd,
                 std::uintptr_t start, std::size_t size);

// Scans the engine image for dwords whose value lies in [lo,hi] - i.e. static
// pointers that reference the given heap region. Returns their locations.
std::vector<std::uintptr_t> findPointersInto(std::uintptr_t imageBase,
                                             std::uintptr_t imageEnd,
                                             std::uintptr_t lo, std::uintptr_t hi);

// Walks backwards from an embedded behaviour to the nearest object start that
// has the given vtable (e.g. engine::GameObject) - the containing actor.
std::uintptr_t findContainingObject(std::uintptr_t behaviour,
                                    std::uint32_t objectVtable,
                                    std::size_t maxBack);

// Validated memory read (returns false if any part is not readable).
bool readBytes(std::uintptr_t address, void* out, std::size_t size);

}  // namespace recon
}  // namespace bridge
