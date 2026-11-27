project(ACS_TonkaPatch
    LANGUAGES CXX RC
    VERSION 1.0.0
)

patchfix_add_game(ARCH x64)

# Ship the INI next to the ASI in the build output.
add_custom_command(TARGET ac-syndicate POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/${PROJECT_NAME}.ini"
        "$<TARGET_FILE_DIR:ac-syndicate>/${PROJECT_NAME}.ini"
)

# DLAA: NVIDIA's NGX loader is linked statically and the DLSS runtime ships
# beside the ASI, where the DLAA hook points NGX to look for it.
target_link_libraries(ac-syndicate PRIVATE NGX::SDK)
add_custom_command(TARGET ac-syndicate POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${DLSS_RUNTIME_DLL}"
        "$<TARGET_FILE_DIR:ac-syndicate>/nvngx_dlss.dll"
)
