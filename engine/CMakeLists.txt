add_library(LeviEngine STATIC
    src/Engine.cpp
    src/AssetManager.cpp
    src/ComponentRegistry.cpp
    src/LuaScriptManager.cpp
    src/Input.cpp
    src/Camera2D.cpp
    src/Physics2D.cpp
    src/Modules.cpp
    src/SceneSerializer.cpp
    include/Levi/Engine.h
    include/Levi/AssetManager.h
    include/Levi/ComponentRegistry.h
    include/Levi/LuaScriptManager.h
    include/Levi/Math.h
    include/Levi/Components.h
    include/Levi/Input.h
    include/Levi/Camera2D.h
    include/Levi/Physics2D.h
    include/Levi/Modules.h
    include/Levi/SceneSerializer.h
    include/Levi/ScriptComponent.h
    include/Levi/SystemManager.h
)

target_include_directories(LeviEngine PUBLIC
    include
)

# Runtime engine intentionally excludes ImGui so standalone players stay lightweight.
target_link_libraries(LeviEngine PUBLIC
    SDL3::SDL3-static
    SDL3_image::SDL3_image-static
    flecs_static
    box2d
    liblua
    sol2
)

# sol2 template instantiations in LuaScriptManager exceed the 16-bit COFF section limit in debug builds on Windows.
if(MINGW)
    target_compile_options(LeviEngine PRIVATE -Wa,-mbig-obj)
elseif(MSVC)
    target_compile_options(LeviEngine PRIVATE /bigobj)
endif()
