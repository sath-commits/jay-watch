# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

cmake_minimum_required(VERSION 3.16)
include("${CMAKE_CURRENT_LIST_DIR}/cmake/project.cmake")
# tools/board.sh stamps local-TTS builds with a version that rises each minute,
# so an over-the-air update (CONFIG_MUSE_OTA_PULL) only ever moves forward.
set(MUSE_FW_VERSION_FILE "${CMAKE_BINARY_DIR}/muse_fw_version.txt")
if(EXISTS "${MUSE_FW_VERSION_FILE}")
    file(STRINGS "${MUSE_FW_VERSION_FILE}" PROJECT_VER LIMIT_COUNT 1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MUSE_FW_VERSION_FILE}")
endif()
# The kids' watch (tools/muse/board.sh build watch-206 passes -DWATCH_APP=1):
# its own firmware name and version, which its server's update check goes by
# (docs/protocol.md). cmake/validate_config.cmake checks it against
# CONFIG_WATCH_APP.
if(WATCH_APP)
    set(WATCH_VERSION_FILE "${CMAKE_CURRENT_LIST_DIR}/watch_version.txt")
    file(STRINGS "${WATCH_VERSION_FILE}" PROJECT_VER LIMIT_COUNT 1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${WATCH_VERSION_FILE}")
    project(jay-watch)
else()
    project(muse-gadget)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/cmake/validate_config.cmake")
