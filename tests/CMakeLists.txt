add_executable(LeviLifecycleTest
    LuaScriptManagerLifecycleTest.cpp
)

target_link_libraries(LeviLifecycleTest PRIVATE LeviEngine)
target_compile_definitions(LeviLifecycleTest PRIVATE
    LEVI_TEST_PROJECT_DIR="${CMAKE_SOURCE_DIR}/projects/demo-project"
)

add_test(NAME lua_script_manager_lifecycle COMMAND LeviLifecycleTest)

add_executable(UndoRedoManagerTest
    UndoRedoManagerTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/UndoRedoManager.cpp
)
target_include_directories(UndoRedoManagerTest PRIVATE ${CMAKE_SOURCE_DIR}/editor/src)
add_test(NAME undo_redo_manager COMMAND UndoRedoManagerTest)

add_executable(DeleteEntityCommandTest
    DeleteEntityCommandTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/DeleteEntityCommand.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/UndoRedoManager.cpp
)
target_include_directories(DeleteEntityCommandTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src
    ${CMAKE_SOURCE_DIR}/engine/include
)
target_link_libraries(DeleteEntityCommandTest PRIVATE LeviEngine)
add_test(NAME delete_entity_command COMMAND DeleteEntityCommandTest)

add_executable(SceneSerializerTest SceneSerializerTest.cpp)
target_link_libraries(SceneSerializerTest PRIVATE LeviEngine)
add_test(NAME scene_serializer COMMAND SceneSerializerTest)

add_executable(Physics2DTest Physics2DTest.cpp)
target_link_libraries(Physics2DTest PRIVATE LeviEngine)
add_test(NAME physics_2d COMMAND Physics2DTest)

add_executable(PhysicsModuleTest PhysicsModuleTest.cpp)
target_link_libraries(PhysicsModuleTest PRIVATE LeviEngine)
add_test(NAME physics_module COMMAND PhysicsModuleTest)

add_executable(Camera2DTest Camera2DTest.cpp)
target_link_libraries(Camera2DTest PRIVATE LeviEngine)
add_test(NAME camera_2d COMMAND Camera2DTest)

add_executable(EngineLifecycleTest EngineLifecycleTest.cpp)
target_link_libraries(EngineLifecycleTest PRIVATE LeviEngine)
add_test(NAME engine_lifecycle COMMAND EngineLifecycleTest)

add_executable(PlatformFileOpenerTest
    PlatformFileOpenerTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/PlatformFileOpener.cpp
)
target_include_directories(PlatformFileOpenerTest PRIVATE ${CMAKE_SOURCE_DIR}/editor/src)
if(WIN32)
    target_link_libraries(PlatformFileOpenerTest PRIVATE shell32)
endif()
add_test(NAME platform_file_opener COMMAND PlatformFileOpenerTest)

add_executable(CreateEntityCommandTest
    CreateEntityCommandTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/CreateEntityCommand.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/UndoRedoManager.cpp
)
target_include_directories(CreateEntityCommandTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src
    ${CMAKE_SOURCE_DIR}/engine/include
)
target_link_libraries(CreateEntityCommandTest PRIVATE LeviEngine imgui)
add_test(NAME create_entity_command COMMAND CreateEntityCommandTest)

add_executable(SceneHierarchyTest
    SceneHierarchyTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/SceneHierarchy.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/CreateEntityCommand.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/DeleteEntityCommand.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/UndoRedoManager.cpp
)
target_include_directories(SceneHierarchyTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src
    ${CMAKE_SOURCE_DIR}/engine/include
    ${CMAKE_SOURCE_DIR}/third_party/imgui
)
target_link_libraries(SceneHierarchyTest PRIVATE LeviEngine imgui)
add_test(NAME scene_hierarchy COMMAND SceneHierarchyTest)

add_executable(InspectorTest
    InspectorTest.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/Inspector.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/ComponentEditorRegistry.cpp
    ${CMAKE_SOURCE_DIR}/editor/src/UndoRedoManager.cpp
)
target_include_directories(InspectorTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src
    ${CMAKE_SOURCE_DIR}/engine/include
    ${CMAKE_SOURCE_DIR}/third_party/imgui
)
target_link_libraries(InspectorTest PRIVATE LeviEngine imgui)
add_test(NAME inspector COMMAND InspectorTest)

add_executable(LuaBoundaryAndRegistriesTest LuaBoundaryAndRegistriesTest.cpp)
target_link_libraries(LuaBoundaryAndRegistriesTest PRIVATE LeviEngine)
add_test(NAME lua_boundary_and_registries COMMAND LuaBoundaryAndRegistriesTest)

add_executable(ProjectSwitchTransactionTest ProjectSwitchTransactionTest.cpp)
target_link_libraries(ProjectSwitchTransactionTest PRIVATE LeviEngine)
add_test(NAME project_switch_transaction COMMAND ProjectSwitchTransactionTest)

add_executable(LuaHotReloadTest LuaHotReloadTest.cpp)
target_link_libraries(LuaHotReloadTest PRIVATE LeviEngine)
add_test(NAME lua_hot_reload COMMAND LuaHotReloadTest)
