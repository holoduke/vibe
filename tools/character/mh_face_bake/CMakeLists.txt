# mh_face_bake: a MetaHuman head's face poses through RigLogic (tools/character/mh_face_shapes.py runs it).
# OpenRigLogic (MIT) is not in the repo: point ORL_DIR at a checkout of it.
#   cmake -S tools/character/mh_face_bake -B <build dir> -DORL_DIR=C:/Users/gillis/dev/mh_project/tools/OpenRigLogic
#   cmake --build <build dir> --config Release
cmake_minimum_required(VERSION 3.14)
project(mh_face_bake CXX)
set(CMAKE_CXX_STANDARD 17)
set(ORL_DIR "C:/Users/gillis/dev/mh_project/tools/OpenRigLogic" CACHE PATH "OpenRigLogic checkout")
add_subdirectory(${ORL_DIR} orl EXCLUDE_FROM_ALL)
add_executable(mh_face_bake mh_face_bake.cpp)
target_link_libraries(mh_face_bake PRIVATE riglogic4)
# mh_body_dump: a MetaHuman's whole body out of body.dna, for the made garments (tools/character/garments/sew.py).
add_executable(mh_body_dump mh_body_dump.cpp)
target_link_libraries(mh_body_dump PRIVATE riglogic4)
