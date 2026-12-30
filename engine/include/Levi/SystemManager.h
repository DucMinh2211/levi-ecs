#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <sol/sol.hpp>
#include <string>
#include <vector>

namespace Levi {

    struct LuaSystem {
        std::string name;
        std::vector<std::string> queryComponents;
        sol::protected_function callback;
        bool isEnabled = true;
        std::uint64_t ownerId = 0;
        std::size_t consecutiveErrors = 0;
        bool quarantined = false;
    };

    class SystemManager {
    public:
        static constexpr std::size_t MaxConsecutiveErrors = 3;

        SystemManager() = default;

        bool hasSystemOwnedByOther(const std::string& name, std::uint64_t ownerId) const {
            for (const auto& sys : systems_) {
                if (sys.name == name && ownerId != 0 && sys.ownerId != 0 && sys.ownerId != ownerId) {
                    return true;
                }
            }
            return false;
        }

        bool registerSystem(const std::string& name, const std::vector<std::string>& query,
                            sol::protected_function callback, std::uint64_t ownerId = 0) {
            if (hasSystemOwnedByOther(name, ownerId)) {
                return false;
            }

            // Update an existing registration owned by the same script in place.
            for (auto& sys : systems_) {
                if (sys.name == name) {
                    sys.queryComponents = query;
                    sys.callback = std::move(callback);
                    sys.ownerId = ownerId;
                    sys.consecutiveErrors = 0;
                    sys.quarantined = false;
                    std::cout << "[SystemManager] Updated existing system: " << name << std::endl;
                    return true;
                }
            }

            LuaSystem system;
            system.name = name;
            system.queryComponents = query;
            system.callback = std::move(callback);
            system.isEnabled = true;
            system.ownerId = ownerId;
            systems_.push_back(std::move(system));
            return true;
        }

        void removeSystemsByOwner(std::uint64_t ownerId) {
            if (ownerId == 0) return;
            systems_.erase(std::remove_if(systems_.begin(), systems_.end(),
                                          [ownerId](const LuaSystem& sys) { return sys.ownerId == ownerId; }),
                           systems_.end());
        }

        void replaceSystemsForOwner(std::uint64_t ownerId, std::vector<LuaSystem> replacement) {
            removeSystemsByOwner(ownerId);
            for (auto& sys : replacement) {
                sys.ownerId = ownerId;
                sys.consecutiveErrors = 0;
                sys.quarantined = false;
                systems_.push_back(std::move(sys));
            }
        }

        std::vector<LuaSystem>& getSystems() { return systems_; }
        const std::vector<LuaSystem>& getSystems() const { return systems_; }

        void clear() { systems_.clear(); }

    private:
        std::vector<LuaSystem> systems_;
    };

} // namespace Levi
