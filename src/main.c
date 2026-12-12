/* PS5 Cheat Hub - start, single instance, shutdown. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

#define PROC_NAME "cheathub.elf"

#define EMBED(sym, file)                                                                                             \
  __asm__(".section .rodata\n.global " #sym "\n.global " #sym "_size\n.balign 16\n" #sym ":\n.incbin \"" file "\"\n" \
          "1:\n.byte 0\n.balign 8\n" #sym "_size:\n.quad 1b - " #sym "\n.previous\n")
EMBED(web_index, "web/index.html");
EMBED(web_icon, "assets/icon0.png");
EMBED(tile_param, "assets/param.json");

/* True when something answers on our port. Sends the quit request when asked to. */
static bool old_instance(bool quit) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  struct timeval tv = {.tv_sec = 2};
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)http_port())};
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  bool up = fd >= 0 && !connect(fd, (struct sockaddr *)&a, sizeof a);
  if (up && quit) {
    static const char q[] = "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1\r\nX-CheatHub: 1\r\nContent-Length: 2\r\n\r\n{}";
    char b[256];
    if (send(fd, q, sizeof q - 1, MSG_NOSIGNAL) > 0) (void)!recv(fd, b, sizeof b, 0);
  }
  if (fd >= 0) close(fd);
  return up;
}

#ifdef __PROSPERO__
static void kill_old(const char *name, int pid, void *ud) {
  (void)ud;
  if (pid != getpid() && !strcmp(name, PROC_NAME)) kill(pid, SIGKILL);
}
#endif

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  if (getenv("CH_DATA")) snprintf(g_data, sizeof g_data, "%s", getenv("CH_DATA"));
  if (plat_init()) {
    plat_notify("Cheat Hub: no kernel access. Run the jailbreak again.");
    return 1;
  }
  /* Starting the app twice replaces our own earlier instance, and nothing else. */
  bool again = old_instance(true);
  if (again)
    for (int i = 0; i < 20 && old_instance(false); i++) usleep(200000);
#ifdef __PROSPERO__
  plat_processes(kill_old, NULL);
  syscall(SYS_thr_set_name, -1, PROC_NAME);
#endif
  if (mkdir_p(g_data)) {
    plat_notify("Cheat Hub: cannot write to %s", g_data);
    return 1;
  }
  ch_log("info", "PS5 Cheat Hub " CH_VERSION);
  api_init();
  db_init();
  cJSON_Delete(sources_get());

  pthread_t web, mon;
  if (ch_thread(&web, http_thread, NULL) || ch_thread(&mon, engine_monitor, NULL)) {
    plat_notify("Cheat Hub could not start.");
    return 1;
  }
  char url[40];
  snprintf(url, sizeof url, "http://127.0.0.1:%d/", http_port());
  bool tile = !plat_install_tile(false);
  if (tile) plat_notify("Cheat Hub " CH_VERSION " is ready.\nOpen it from Media on the home screen.");
  else plat_notify("Cheat Hub " CH_VERSION " is ready.\nIts page opens now. Start Cheat Hub again to reopen it.");
  /* Starting it a second time is the way in when the icon is missing. */
  if (!tile || again) plat_open_page(url, again);

  while (!g_quit) sleep(1);
  /* Cheats stay on in the running game; the saved originals let the next start switch them off. */
  http_stop();
  engine_stop();
  pthread_join(web, NULL);
  pthread_join(mon, NULL);
  return 0;
}
