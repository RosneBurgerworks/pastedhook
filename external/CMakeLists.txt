if(EnableClip AND EnableVisuals)
    target_sources(cathook PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/clip/src/clip.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/clip/src/image.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/clip/src/clip_x11.cpp")
    target_compile_definitions(cathook PRIVATE CLIP_ENABLE_IMAGE=1)
endif()

target_include_directories(cathook PRIVATE "${CMAKE_CURRENT_LIST_DIR}/TF2_NavFile_Reader")
target_include_directories(cathook PRIVATE "${CMAKE_CURRENT_LIST_DIR}/clip/includes")
