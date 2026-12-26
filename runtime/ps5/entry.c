/* Packaged PS5 titles start with a fixed data tree and no game arguments.
 * The shared host entry can use the normal argv contract independently of
 * what a particular system launcher passes to the SDK CRT. */
int ssbu_game_main(int argc, char **argv);
int main(void) {
    static char title[] = "SSBU";
    /* REVIEW: online play is off by default because "--online" is not passed here (settings_online) and
     * ps5/boot.c sets no SSBU_NET_* variable: net_configured() is 0, so no lobby, relay, game server or
     * region is contacted. Keep it so until online play on the PS5 is decided on. */
    char *argv[] = {title, 0};
    return ssbu_game_main(1, argv);
}
