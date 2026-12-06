/* udpdump PORT SECONDS: print UDP payloads arriving on PORT (debug tool for the MPC) */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv) {
    int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((unsigned short)atoi(argv[1]));
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { perror("bind"); return 1; }
    struct timeval tv = {1, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    time_t end = time(NULL) + atoi(argv[2]); char buf[2048];
    while (time(NULL) < end) { ssize_t n = recv(s, buf, sizeof buf - 1, 0); if (n > 0) { buf[n] = 0; printf("--- %zd\n%s\n", n, buf); fflush(stdout); } }
    return 0;
}
