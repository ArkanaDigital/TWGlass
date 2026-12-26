// SPDX-License-Identifier: AGPL-3.0-or-later
/* Goggles N3 build of mods/music: maps the shared program's contract names to the n3 block of
 * mods/music/contract.json, which the build generated as TG_N3_*. Nothing here is a value of its own. */
#ifndef MUSIC_N3_CONTRACT_H
#define MUSIC_N3_CONTRACT_H

#include "../../gen/tg_music_contract.h"

#undef TG_MUSIC_MOD
#define TG_MUSIC_MOD TG_N3_MOD
#undef TG_MUSIC_SOCKET
#define TG_MUSIC_SOCKET TG_N3_SOCKET
#undef TG_MUSIC_STATE
#define TG_MUSIC_STATE "music.pid"
#undef TG_MUSIC_LOG
#define TG_MUSIC_LOG TG_N3_LOG
#undef TG_MUSIC_LOG_MAX_BYTES
#define TG_MUSIC_LOG_MAX_BYTES TG_N3_LOG_MAX_BYTES
#undef TG_MUSIC_SONGS_MAX
#define TG_MUSIC_SONGS_MAX TG_N3_SONGS_MAX
#undef TG_MUSIC_FOLDER_SD
#define TG_MUSIC_FOLDER_SD TG_N3_FOLDER_SD
#undef TG_MUSIC_FOLDER_INTERNAL
#define TG_MUSIC_FOLDER_INTERNAL TG_N3_FOLDER_INTERNAL
#undef TG_MUSIC_FILMS_SD
#define TG_MUSIC_FILMS_SD TG_N3_FILMS_SD
#undef TG_MUSIC_FILMS_INTERNAL
#define TG_MUSIC_FILMS_INTERNAL TG_N3_FILMS_INTERNAL
#undef TG_MUSIC_FILM_LOCK
#define TG_MUSIC_FILM_LOCK TG_N3_FILM_LOCK
#undef TG_MUSIC_DRIVE
#define TG_MUSIC_DRIVE TG_N3_DRIVE
#undef TG_MUSIC_PHONE
#define TG_MUSIC_PHONE TG_N3_PHONE
#undef TG_MUSIC_PHONE_PORT
#define TG_MUSIC_PHONE_PORT TG_N3_PHONE_PORT
#undef TG_MUSIC_PAGE
#define TG_MUSIC_PAGE TG_N3_PAGE

#define N3_ION TG_N3_ION

#endif /* MUSIC_N3_CONTRACT_H */
