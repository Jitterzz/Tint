/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: the icon on the PS5 home screen. It opens the Tint page in the
 * console's own browser. The payload still has to be running.
 *
 * This is the same way Payload Manager and ftpsrv add theirs: a folder with
 * a param.json and an icon, handed to the PS5's own app installer.
 */
#include "app.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util.h"

#define TILE_ID  "TINT00001"
#define TILE_DIR "/user/app/" TILE_ID

#define TEXT2(x) #x
#define TEXT(x)  TEXT2(x)

int sceAppInstUtilInitialize(void) OPTIONAL;
int sceAppInstUtilTerminate(void) OPTIONAL;
int sceAppInstUtilAppInstallTitleDir(const char *id, const char *dir, void *unused) OPTIONAL;
int sceAppInstUtilAppUnInstall(const char *id) OPTIONAL;

extern const char icon_png[];
extern const char icon_png_end[];

static const char param_json[] =
    "{\n"
    "    \"titleId\": \"" TILE_ID "\",\n"
    "    \"applicationCategoryType\": 65536,\n"
    "    \"deeplinkUri\": \"http://127.0.0.1:" TEXT(TINT_PORT) "/\",\n"
    "    \"localizedParameters\": {\n"
    "        \"defaultLanguage\": \"en-US\",\n"
    "        \"en-US\": {\n"
    "            \"titleName\": \"" TINT_NAME "\"\n"
    "        }\n"
    "    }\n"
    "}\n";

int tile_installed(void) {
  struct stat st;
  return stat(TILE_DIR "/sce_sys/param.json", &st) == 0 && st.st_size > 0;
}

static int make_dir(const char *path) {
  return mkdir(path, 0755) && errno != EEXIST ? -1 : 0;
}

static int add_tile(void) {
  if (make_dir(TILE_DIR) || make_dir(TILE_DIR "/sce_sys") ||
      write_file(TILE_DIR "/sce_sys/icon0.png", icon_png,
                 (size_t)(icon_png_end - icon_png)) ||
      write_file(TILE_DIR "/sce_sys/param.json", param_json, sizeof(param_json) - 1)) {
    say("icon: could not write its files (errno %d)", errno);
    return -1;
  }
  const int rc = sceAppInstUtilAppInstallTitleDir(TILE_ID, "/user/app/", NULL);
  say("icon: installer answered %08x", (unsigned)rc);
  if (rc)
    unlink(TILE_DIR "/sce_sys/param.json"); /* so the page offers it again */
  return rc ? -1 : 0;
}

static int remove_tile(void) {
  const int rc = sceAppInstUtilAppUnInstall(TILE_ID);
  say("icon: uninstaller answered %08x", (unsigned)rc);
  unlink(TILE_DIR "/sce_sys/param.json");
  unlink(TILE_DIR "/sce_sys/icon0.png");
  rmdir(TILE_DIR "/sce_sys");
  rmdir(TILE_DIR);
  return rc ? -1 : 0;
}

static void *tile_main(void *arg) {
  const int adding = arg != NULL;
  int rc = -1;

  if (!sceAppInstUtilInitialize || !sceAppInstUtilAppInstallTitleDir ||
      !sceAppInstUtilAppUnInstall) {
    say("icon: this firmware has no installer for it");
  } else if ((rc = sceAppInstUtilInitialize())) {
    say("icon: installer did not start (%08x)", (unsigned)rc);
  } else {
    rc = adding ? add_tile() : remove_tile();
    if (sceAppInstUtilTerminate)
      sceAppInstUtilTerminate();
  }
  app_lock();
  app.tile = rc ? TILE_FAILED : adding ? TILE_ADDED : TILE_REMOVED;
  app_unlock();
  return NULL;
}

void tile_start(int add) {
  pthread_t id;

  app_lock();
  const int busy = app.tile == TILE_WORKING;
  if (!busy)
    app.tile = TILE_WORKING;
  app_unlock();
  if (busy)
    return;

  if (pthread_create(&id, NULL, tile_main, add ? (void *)1 : NULL)) {
    app_lock();
    app.tile = TILE_FAILED;
    app_unlock();
    return;
  }
  pthread_detach(id);
}
