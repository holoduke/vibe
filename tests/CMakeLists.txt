add_executable(vibe_tests
    test_physics.cpp
    test_collision.cpp
    test_tri_collision.cpp
    test_frustum.cpp
    test_range_alloc.cpp
    test_tex_stream.cpp
    test_site_store.cpp
    test_globe.cpp
    test_sector.cpp
    test_region_tile.cpp
    test_terrain_keep.cpp
    test_npc.cpp
    test_medic.cpp
    test_vehicle_space.cpp
    test_hit_physics.cpp
    test_traffic_centre.cpp
    test_security.cpp
    test_taxi.cpp
    test_gate.cpp
    test_rock_rule.cpp
    test_shark.cpp
    test_road_surface.cpp
    test_sound_space.cpp
    test_sound_occlusion.cpp
    test_jet_roar.cpp
    test_glass.cpp
    test_car_damage.cpp
    test_car_deform.cpp
    test_car_damage_where.cpp
    test_car_entry.cpp
    test_cage_car.cpp
    test_cage_crash.cpp
    test_water_course.cpp
    test_water_solver.cpp
    test_flight.cpp
    test_static_cells.cpp
    test_mesh_lod.cpp
    test_veg_lod.cpp
    test_object_field.cpp
    test_jobs.cpp
    test_world_places.cpp
    test_residential.cpp
    test_station_music.cpp
    test_road_signs.cpp
    test_asset_pack.cpp
    test_gpu_particles.cpp
    test_weather_surface.cpp
    test_ragdoll_joints.cpp
    test_garden.cpp
    test_server.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/mesh_lod.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/water_course.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/log.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/jobs.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/garden.cpp
    ${CMAKE_SOURCE_DIR}/src/engine/eztree.cpp
)

target_link_libraries(vibe_tests PRIVATE
    vibe_core
    vibe_server_core
    meshoptimizer
    Vulkan::Vulkan
    GPUOpen::VulkanMemoryAllocator
    Catch2::Catch2WithMain
)

target_compile_definitions(vibe_tests PRIVATE VIBE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
include(Catch)
catch_discover_tests(vibe_tests)

# Character animation (src/anim). Separate binary: it links ozz and the offline importers.
add_executable(vibe_anim_tests
    anim/test_skeleton.cpp
    anim/test_runtime.cpp
    anim/test_import.cpp
    anim/test_motion.cpp
    anim/test_animator.cpp
    anim/test_net.cpp
    anim/test_posture.cpp
)
target_link_libraries(vibe_anim_tests PRIVATE
    vibe_anim_offline
    Catch2::Catch2WithMain
)
target_compile_definitions(vibe_anim_tests PRIVATE VIBE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
catch_discover_tests(vibe_anim_tests)
