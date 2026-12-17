#pragma once

#include "ComponentEditorRegistry.h"
#include "UndoRedoManager.h"

#include <cstddef>
#include <flecs.h>
#include <string>

namespace Levi {

    class Inspector {
    public:
        Inspector();
        explicit Inspector(ComponentEditorRegistry registry);
        ~Inspector() = default;

        void render(flecs::entity entity, const std::string& projectPath, UndoRedoManager& history);

        ComponentEditorRegistry& componentRegistry() { return registry_; }
        const ComponentEditorRegistry& componentRegistry() const { return registry_; }
        std::size_t pendingEditCount() const { return tracker_.pendingEditCount(); }

    private:
        ComponentEditorRegistry registry_;
        InspectorEditTracker tracker_;
        std::string nameBuffer_;
        bool nameEditActive_ = false;
    };

} // namespace Levi
