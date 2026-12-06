/* udprelay: UDP to the MPC for the Python test tools. macOS's Local Network protection drops packets of the
 * Homebrew / Apple Python silently (its Python.app bundle cannot ask, so it is never listed in Privacy & Security);
 * a plain command line tool like this one counts as the terminal's and gets through.
 * Usage: udprelay HOST PORT. stdin: packets, each a u16 length (little endian) + bytes, sent to HOST:PORT.
 * stdout: every packet that comes back, framed the same way. Ends when stdin closes. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

static int read_full(int fd, unsigned char *b, size_t n) {
    for (size_t got = 0; got < n;) {
        ssize_t r = read(fd, b + got, n - got);
        if (r <= 0) return 0;
        got += (size_t)r;
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: udprelay HOST PORT\n"); return 2; }
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET; to.sin_port = htons((unsigned short)atoi(argv[2]));
    if (s < 0 || inet_pton(AF_INET, argv[1], &to.sin_addr) != 1) { perror("udprelay"); return 1; }
    setvbuf(stdout, NULL, _IONBF, 0);
    unsigned char b[65536];
    for (;;) {
        struct pollfd p[2] = {{0, POLLIN, 0}, {s, POLLIN, 0}};
        if (poll(p, 2, -1) < 0) return 1;
        if (p[1].revents & POLLIN) {   /* an answer: framed to stdout */
            ssize_t n = recv(s, b + 2, sizeof b - 2, 0);
            if (n > 0) { b[0] = (unsigned char)(n & 255); b[1] = (unsigned char)(n >> 8); if (write(1, b, (size_t)n + 2) < 0) return 1; }
        }
        if (p[0].revents & (POLLIN | POLLHUP)) {   /* a packet to send */
            unsigned char h[2];
            if (!read_full(0, h, 2)) return 0;
            size_t n = (size_t)h[0] | (size_t)h[1] << 8;
            if (!read_full(0, b, n)) return 0;
            sendto(s, b, n, 0, (struct sockaddr *)&to, sizeof to);
        }
    }
}
