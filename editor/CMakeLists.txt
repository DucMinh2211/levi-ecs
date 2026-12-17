add_executable(LeviEditor 
    src/main.cpp
    src/ProjectExplorer.cpp
    src/ProjectExplorer.h
    src/PlatformFileOpener.cpp
    src/PlatformFileOpener.h
    src/SceneHierarchy.cpp
    src/SceneHierarchy.h
    src/ComponentEditorRegistry.cpp
    src/ComponentEditorRegistry.h
    src/Inspector.cpp
    src/Inspector.h
    src/UndoRedoManager.cpp
    src/UndoRedoManager.h
    src/CreateEntityCommand.cpp
    src/CreateEntityCommand.h
    src/DeleteEntityCommand.cpp
    src/DeleteEntityCommand.h
)

target_include_directories(LeviEditor PRIVATE 
    ${CMAKE_SOURCE_DIR}/engine/include
)

target_link_libraries(LeviEditor PRIVATE LeviEngine nfd)

if(WIN32)
    target_link_libraries(LeviEditor PRIVATE shell32)
endif()

# Link ImGui and GLAD for editor
# target_link_libraries(LeviEditor PRIVATE ImGui GLAD)
