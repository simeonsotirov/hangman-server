#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <pthread.h>
#include "game.h"

typedef struct {
    secret_word_t   words[2];    /* [0]=A's word (B guesses), [1]=B's word (A guesses) */
    int             fds[2];
    pthread_mutex_t mutex;
    pthread_cond_t  cond;
    int             done_count;
} game_t;

typedef struct {
    game_t *game;
    int     idx;
} thread_arg_t;

/* Read one line from fd into buf (max-1 chars). Returns chars read or -1 on error/EOF. */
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

/* Build comma-space separated letter string from a letter_set, alphabetical order. */
static void letters_to_csv(letter_set_t set, char *buf, size_t size)
{
    size_t len = 0;
    bool first = true;
    for (char c = 'a'; c <= 'z'; c++) {
        if (!letter_set_contains(set, c)) continue;
        if (!first && len + 3 < size) {
            buf[len++] = ',';
            buf[len++] = ' ';
        }
        if (len + 1 < size) buf[len++] = c;
        first = false;
    }
    buf[len] = '\0';
}

/* Send masked word + incorrect guesses CSV to fd. */
static void send_state(int fd, const secret_word_t *word)
{
    char masked[word->word_length + 1];
    for (size_t i = 0; i < word->word_length; i++) {
        char c;
        masked[i] = (secret_word_letter_at(word, i, &c) == SECRET_WORD_LETTER_REVEALED) ? c : '_';
    }
    masked[word->word_length] = '\0';

    char incorrect[128];
    letters_to_csv(word->incorrect_guesses, incorrect, sizeof(incorrect));

    dprintf(fd, "%s\n%s\n", masked, incorrect);
}

static void *handle_client(void *arg)
{
    thread_arg_t *targ = (thread_arg_t *)arg;
    game_t *game = targ->game;
    int idx = targ->idx;
    int fd  = game->fds[idx];
    secret_word_t *my_word = &game->words[1 - idx];

    send_state(fd, my_word);

    while (!secret_word_is_solved(my_word)) {
        char line[16];
        if (read_line(fd, line, sizeof(line)) < 0) break;
        char guess = normalize(line[0]);
        if (is_letter(guess))
            secret_word_guess(my_word, guess);
        send_state(fd, my_word);
    }

    /* Barrier: wait for both players to finish. */
    pthread_mutex_lock(&game->mutex);
    game->done_count++;
    pthread_cond_broadcast(&game->cond);
    while (game->done_count < 2)
        pthread_cond_wait(&game->cond, &game->mutex);
    pthread_mutex_unlock(&game->mutex);

    /* Determine result from this player's perspective. */
    size_t my_wrongs  = secret_word_incorrect_guess_count(&game->words[1 - idx]);
    size_t opp_wrongs = secret_word_incorrect_guess_count(&game->words[idx]);

    const char *result;
    if      (my_wrongs < opp_wrongs) result = "WIN";
    else if (my_wrongs > opp_wrongs) result = "LOSE";
    else                              result = "TIE";

    char my_csv[128], opp_csv[128];
    letters_to_csv(game->words[1 - idx].incorrect_guesses, my_csv,  sizeof(my_csv));
    letters_to_csv(game->words[idx].incorrect_guesses,     opp_csv, sizeof(opp_csv));

    dprintf(fd, "%s\n%s\n%s\n", result, my_csv, opp_csv);
    close(fd);
    return NULL;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <port>\n", argv[0]);
        return 1;
    }

    int port = atoi(argv[1]);

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_addr.s_addr = INADDR_ANY,
        .sin_port        = htons((uint16_t)port),
    };
    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if (listen(server_fd, 8) < 0) {
        perror("listen");
        return 1;
    }

    printf("Listening on %d...\n", port);
    fflush(stdout);

    game_t game;
    memset(&game, 0, sizeof(game));
    pthread_mutex_init(&game.mutex, NULL);
    pthread_cond_init(&game.cond, NULL);

    /* Accept exactly 2 valid clients. */
    int connected = 0;
    char word_buf[256];

    while (connected < 2) {
        int fd = accept(server_fd, NULL, NULL);
        if (fd < 0) continue;

        if (read_line(fd, word_buf, sizeof(word_buf)) < 0) {
            close(fd);
            continue;
        }

        secret_word_t tmp;
        if (!secret_word_init_from_c_string(&tmp, word_buf)) {
            dprintf(fd, "ERROR\n");
            close(fd);
            continue;
        }

        dprintf(fd, "OK\n");
        game.words[connected] = tmp;
        game.fds[connected]   = fd;
        connected++;
    }

    /* No more connections accepted — stop listening. */
    close(server_fd);

    thread_arg_t args[2] = {{&game, 0}, {&game, 1}};
    pthread_t threads[2];
    pthread_create(&threads[0], NULL, handle_client, &args[0]);
    pthread_create(&threads[1], NULL, handle_client, &args[1]);
    pthread_join(threads[0], NULL);
    pthread_join(threads[1], NULL);

    secret_word_free(&game.words[0]);
    secret_word_free(&game.words[1]);
    pthread_mutex_destroy(&game.mutex);
    pthread_cond_destroy(&game.cond);
    return 0;
}
