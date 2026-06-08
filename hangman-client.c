#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* Read one line from fd into buf (max-1 chars). Returns chars read or -1. */
static ssize_t read_line(int fd, char *buf, size_t max)
{
    size_t i = 0;
    while (i < max - 1) {
        char c;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0) return -1;
        if (c == '\n') break;
        if (c != '\r') buf[i++] = c;
    }
    buf[i] = '\0';
    return (ssize_t)i;
}

int main(int argc, char *argv[])
{
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <host> <port> <opponent-word>\n", argv[0]);
        return 1;
    }

    const char *host = argv[1];
    int         port = atoi(argv[2]);
    const char *word = argv[3];

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port   = htons((uint16_t)port),
    };
    if (inet_pton(AF_INET, host, &addr.sin_addr) <= 0) {
        fprintf(stderr, "Invalid address: %s\n", host);
        return 1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect");
        return 1;
    }

    /* Send proposed word. */
    dprintf(fd, "%s\n", word);

    /* Read OK or ERROR. */
    char resp[64];
    if (read_line(fd, resp, sizeof(resp)) < 0 || strcmp(resp, "OK") != 0) {
        fprintf(stderr, "Server rejected word: %s\n", resp);
        close(fd);
        return 1;
    }

    /* Game loop: receive state, print, guess, repeat until word solved. */
    char masked[512], incorrect[256];
    for (;;) {
        if (read_line(fd, masked,    sizeof(masked))    < 0) break;
        if (read_line(fd, incorrect, sizeof(incorrect)) < 0) break;

        printf("Word: %s\n", masked);
        printf("Incorrect guesses: %s\n", incorrect);
        fflush(stdout);

        /* Check if word is fully revealed (no underscores). */
        if (strchr(masked, '_') == NULL) break;

        /* Read one letter from stdin. */
        char guess;
        if (scanf(" %c", &guess) != 1) break;

        dprintf(fd, "%c\n", guess);
    }

    /* Receive end-of-game result. */
    char result[16], my_inc[256], opp_inc[256];
    if (read_line(fd, result,  sizeof(result))  < 0) goto done;
    if (read_line(fd, my_inc,  sizeof(my_inc))  < 0) goto done;
    if (read_line(fd, opp_inc, sizeof(opp_inc)) < 0) goto done;

    const char *msg;
    if      (strcmp(result, "WIN")  == 0) msg = "YOU WIN! :)";
    else if (strcmp(result, "LOSE") == 0) msg = "You Lose! :(";
    else                                   msg = "Tie :/";

    printf("%s\n", msg);
    printf("Your incorrect guesses: %s\n", my_inc);
    printf("Opponent's incorrect guesses: %s\n", opp_inc);
    fflush(stdout);

done:
    close(fd);
    return 0;
}
