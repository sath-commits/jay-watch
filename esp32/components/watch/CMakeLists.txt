# The kids' watch: core/ (the rules, plain C), ui/ (LVGL screens), fonts/ and
# plat/ (this board). Registers empty unless CONFIG_WATCH_APP, as
# muse_wakeword does, so every other build is as it was.
#
# Requirements are resolved before Kconfig is known, so they are listed
# unconditionally; all of them are ESP-IDF's own or already in every build.
set(srcs)
set(includes)
if(CONFIG_WATCH_APP)
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/core/SOURCES.txt" core_srcs)
    foreach(f ${core_srcs})
        list(APPEND srcs "core/${f}")
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/core/SOURCES.txt")

    list(APPEND srcs
        "ui/w_ui.c" "ui/w_theme.c" "ui/w_shape.c" "ui/w_raster.c" "ui/w_jay.c"
        "ui/scr_apps.c" "ui/scr_card.c" "ui/scr_clock.c" "ui/scr_jay.c" "ui/scr_math.c" "ui/scr_maze.c"
        "ui/scr_messages.c" "ui/scr_muse.c" "ui/scr_nest.c" "ui/scr_school.c"
        "ui/scr_settings.c" "ui/scr_snake.c" "ui/scr_steps.c" "ui/scr_tickets.c"
        "ui/scr_timer.c" "ui/scr_today.c" "ui/scr_torch.c" "ui/scr_week.c"
        "ui/scr_wifi.c" "ui/scr_words.c")
    list(APPEND srcs
        "fonts/w_font_15.c" "fonts/w_font_18.c" "fonts/w_font_22.c" "fonts/w_font_28.c"
        "fonts/w_font_52.c" "fonts/w_font_136.c"
        "fonts/w_icon_20.c" "fonts/w_icon_30.c" "fonts/w_icon_56.c")
    list(APPEND srcs
        "plat/w_plat.c" "plat/w_buttons.c" "plat/w_screen.c" "plat/w_pair.c" "plat/w_wifi.c" "plat/w_power.c"
        "plat/w_buzz.c" "plat/w_sound.c" "plat/w_clock.c" "plat/w_motion.c"
        "plat/w_store.c" "plat/w_net.c" "plat/w_vm.c" "plat/w_adpcm.c" "plat/w_ota.c"
        "plat/w_battery.c" "plat/w_console.c" "plat/w_dev.c" "plat/w_replay.c" "plat/w_tts.c")
    list(APPEND includes "core" "ui" "fonts" "plat")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${includes}
    WHOLE_ARCHIVE   # the SDK calls into plat/ by name (muse_watch.h, muse_ui.h)
    REQUIRES muse
    PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_i2c nvs_flash esp_http_client esp-tls
                  mbedtls app_update esp_app_format esp_partition esp_pm esp_wifi
)

if(NOT CONFIG_WATCH_APP)
    return()
endif()

# The file system comes from the component manager only in a watch build
# (idf_component.yml), so it cannot be named in PRIV_REQUIRES above.
idf_component_get_property(watch_littlefs joltwallet__littlefs COMPONENT_LIB)
target_link_libraries(${COMPONENT_LIB} PRIVATE ${watch_littlefs})

# The SDK's LVGL assert handler arrives here mangled: plat/w_lv_assert.h,
# included ahead of every source, puts it back.
target_compile_options(${COMPONENT_LIB} PRIVATE
    "SHELL:-include ${COMPONENT_DIR}/plat/w_lv_assert.h")

# The fonts are generated: as in the desktop harness, their warnings are not ours.
set_source_files_properties(
    "fonts/w_font_15.c" "fonts/w_font_18.c" "fonts/w_font_22.c" "fonts/w_font_28.c"
    "fonts/w_font_52.c" "fonts/w_font_136.c"
    "fonts/w_icon_20.c" "fonts/w_icon_30.c" "fonts/w_icon_56.c"
    PROPERTIES COMPILE_OPTIONS "-w")
# The watch's own code builds with the warnings the host tests use, as errors.
set(watch_warn "-Wall;-Wextra;-Wshadow;-Werror;-Wno-unused-parameter")
foreach(f ${srcs})
    if(NOT f MATCHES "^fonts/")
        set_source_files_properties("${f}" PROPERTIES COMPILE_OPTIONS "${watch_warn}")
    endif()
endforeach()
