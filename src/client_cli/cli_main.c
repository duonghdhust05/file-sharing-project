#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "client/fsp_cli.h"
#include "client/fsp_client_api.h"
#include "common/FSPProtocol.h"

static void print_usage(const char *prog) {
    printf("Su dung: %s [host [port]] | [--host <host>] [--port <port>]\n", prog);
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    uint16_t port = (uint16_t)FSP_DEFAULT_SERVER_PORT;
    int pos_idx = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            long p = strtol(argv[++i], NULL, 10);
            if (p <= 0 || p > 65535) {
                fprintf(stderr, "[Loi] Cong khong hop le\n");
                return 1;
            }
            port = (uint16_t)p;
        } else if (argv[i][0] != '-') {
            if (pos_idx == 0) {
                host = argv[i];
            } else if (pos_idx == 1) {
                long p = strtol(argv[i], NULL, 10);
                if (p <= 0 || p > 65535) {
                    fprintf(stderr, "[Loi] Cong khong hop le\n");
                    return 1;
                }
                port = (uint16_t)p;
            }
            ++pos_idx;
        } else {
            fprintf(stderr, "[Loi] Tham so khong hop le: %s\n", argv[i]);
            return 1;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    fsp_client_t cli;
    fsp_client_init(&cli);
    if (fsp_client_connect(&cli, host, port) != 0) {
        fprintf(stderr, "[Loi] %s\n",
                cli.last_error[0] ? cli.last_error : "Khong the ket noi toi server");
        return 1;
    }

    int interactive = isatty(STDIN_FILENO);
    if (interactive) {
        printf("Da ket noi FSP server %s:%u. Go 'help' de xem danh sach lenh.\n", host,
               (unsigned)port);
    }

    char line[2048];
    while (1) {
        if (interactive) {
            printf("fsp> ");
            fflush(stdout);
        }
        if (!fgets(line, sizeof(line), stdin))
            break;
        fsp_cli_status_t st = fsp_cli_exec_line(&cli, line, stdout, stderr);
        if (st == FSP_CLI_QUIT)
            break;
    }

    fsp_client_disconnect(&cli);
    return 0;
}
