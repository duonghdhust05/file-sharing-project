#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "client/client_net.h"
#include "client/fsp_cli.h"
#include "client/fsp_client_api.h"
#include "client/fsp_i18n.h"
#include "common/FSPProtocol.h"

static void print_usage(const char *prog) {
    printf(fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_USAGE_FMT), prog);
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    uint16_t port = (uint16_t)FSP_DEFAULT_SERVER_PORT;
    int pos_idx = 0;
    client_net_endpoint_t backups[FSP_MAX_ENDPOINTS];
    size_t backup_count = 0;

    fsp_cli_set_lang(FSP_LANG_EN);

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
                fprintf(stderr, "%s", fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BAD_PORT));
                return 1;
            }
            port = (uint16_t)p;
        } else if ((strcmp(argv[i], "--backup") == 0 && i + 1 < argc) ||
                   strncmp(argv[i], "--backup=", 9) == 0) {
            const char *spec = (argv[i][8] == '=') ? (argv[i] + 9) : argv[++i];
            client_net_endpoint_t ep;
            if (backup_count + 1u >= FSP_MAX_ENDPOINTS ||
                client_net_parse_endpoint(spec, &ep) != 0) {
                fprintf(stderr, fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BAD_BACKUP_FMT), spec);
                return 1;
            }
            backups[backup_count++] = ep;
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            fsp_lang_t parsed = FSP_LANG_EN;
            const char *val = argv[++i];
            if (fsp_i18n_parse_lang(val, &parsed) != 0) {
                fprintf(stderr, fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BAD_LANG_FMT), val);
                return 1;
            }
            fsp_cli_set_lang(parsed);
        } else if (argv[i][0] != '-') {
            if (pos_idx == 0) {
                host = argv[i];
            } else if (pos_idx == 1) {
                long p = strtol(argv[i], NULL, 10);
                if (p <= 0 || p > 65535) {
                    fprintf(stderr, "%s", fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BAD_PORT));
                    return 1;
                }
                port = (uint16_t)p;
            }
            ++pos_idx;
        } else {
            fprintf(stderr, fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BAD_ARG_FMT), argv[i]);
            return 1;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    fsp_client_t cli;
    fsp_client_init(&cli);

    const char *active_host = host;
    uint16_t active_port = port;
    int connected = (fsp_client_connect(&cli, host, port) == 0);
    for (size_t b = 0; !connected && b < backup_count; ++b) {
        if (fsp_client_connect(&cli, backups[b].host, backups[b].port) == 0) {
            active_host = backups[b].host;
            active_port = backups[b].port;
            connected = 1;
        }
    }
    if (!connected) {
        char err_msg[256];
        fsp_i18n_format_error(fsp_cli_get_lang(), FSP_ERR_CTX_CONNECT, -1, cli.last_error, err_msg,
                              sizeof(err_msg));
        fprintf(stderr, fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_ERR_PREFIX_FMT), -1, err_msg);
        return 1;
    }

    int interactive = isatty(STDIN_FILENO);
    if (interactive) {
        printf(fsp_i18n_tr(fsp_cli_get_lang(), FSP_MSG_CLI_BANNER_FMT), active_host,
               (unsigned)active_port);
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
