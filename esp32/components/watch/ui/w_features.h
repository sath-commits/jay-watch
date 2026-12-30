/* SPDX-License-Identifier: Apache-2.0 */
/* One switch per feature (components/watch/Kconfig). The desktop harness has
 * them all on. A feature that is off has no code in the build and no tile in
 * the Apps grid. */
#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#ifdef CONFIG_WATCH_FACES
#define W_FEAT_FACES 1
#endif
#ifdef CONFIG_WATCH_TIMETABLE
#define W_FEAT_TIMETABLE 1
#endif
#ifdef CONFIG_WATCH_COUNTDOWNS
#define W_FEAT_COUNTDOWNS 1
#endif
#ifdef CONFIG_WATCH_ACTIVE_MINUTES
#define W_FEAT_ACTIVE_MINUTES 1
#endif
#ifdef CONFIG_WATCH_WORD_PICTURES
#define W_FEAT_WORD_PICTURES 1
#endif
#ifdef CONFIG_WATCH_MATH
#define W_FEAT_MATH 1
#endif
#ifdef CONFIG_WATCH_SNAKE
#define W_FEAT_SNAKE 1
#endif
#ifdef CONFIG_WATCH_NEST
#define W_FEAT_NEST 1
#endif
#ifdef CONFIG_WATCH_WORDS
#define W_FEAT_WORDS 1
#endif
#ifdef CONFIG_WATCH_QUEST
#define W_FEAT_QUEST 1
#endif
#ifdef CONFIG_WATCH_MESSAGES
#define W_FEAT_MESSAGES 1
#endif
#ifdef CONFIG_WATCH_STEPS
#define W_FEAT_STEPS 1
#endif
#ifdef CONFIG_WATCH_SLEEP_LOG
#define W_FEAT_SLEEP_LOG 1
#endif
#ifdef CONFIG_WATCH_MUSE
#define W_FEAT_MUSE 1
#endif
#ifdef CONFIG_WATCH_TORCH
#define W_FEAT_TORCH 1
#endif
#ifdef CONFIG_WATCH_MAZE
#define W_FEAT_MAZE 1
#endif
#else
#define W_FEAT_TORCH 1
#define W_FEAT_MAZE 1
#define W_FEAT_FACES 1
#define W_FEAT_TIMETABLE 1
#define W_FEAT_COUNTDOWNS 1
#define W_FEAT_ACTIVE_MINUTES 1
#define W_FEAT_WORD_PICTURES 1
#define W_FEAT_MATH 1
#define W_FEAT_SNAKE 1
#define W_FEAT_NEST 1
#define W_FEAT_WORDS 1
#define W_FEAT_QUEST 1
#define W_FEAT_MESSAGES 1
#define W_FEAT_STEPS 1
#define W_FEAT_SLEEP_LOG 1
#ifdef W_SIM_MUSE /* off by default, as on the watch */
#define W_FEAT_MUSE 1
#endif
#endif

/* The child's name, as Jay says it. */
#ifdef CONFIG_WATCH_CHILD_NAME
#define W_CHILD_NAME CONFIG_WATCH_CHILD_NAME
#else
#define W_CHILD_NAME "Robin" /* the desktop simulator */
#endif

/* What the watch calls the two parents. */
#ifdef CONFIG_WATCH_PARENT1_NAME
#define W_PARENT1 CONFIG_WATCH_PARENT1_NAME
#define W_PARENT2 CONFIG_WATCH_PARENT2_NAME
#else
#define W_PARENT1 "Dad"
#define W_PARENT2 "Mom"
#endif
