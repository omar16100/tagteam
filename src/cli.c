/* cli.c: the command line. Like claude and codex, a bare word is a prompt:
 * "tagteam <prompt>" opens the chat UI (not ready yet), and
 * "tagteam -p <prompt>" runs the task with no UI and prints the reply. */
#include "tagteam/cli.h"

#include "tagteam/config.h"
#include "tagteam/engine.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char USAGE[] =
    "usage: tagteam [options] [prompt]       open the chat UI (not ready yet)\n"
    "       tagteam -p [options] <prompt>    run the task, print the reply, exit\n"
    "       tagteam version | help\n"
    "\n"
    "options:\n"
    "  -p, --print               no UI; the prompt can also come on stdin\n"
    "  -C, --cd <dir>            a directory in the repository (default: .)\n"
    "  -n, --name <task>         the task name (default: from the prompt)\n"
    "  -l, --ladder <name>       the ladder (default: task.ladder)\n"
    "  --class W|C               the data class of the task (default: task.data_class)\n"
    "  --approve none|edits|all  tool calls to allow in -p mode (default: edits):\n"
    "                            edits = file edits inside the task worktree only;\n"
    "                            all = every call, also shell commands (use with care)\n"
    "  --config <file>           the config file (default: ~/.config/tagteam/config.toml)\n"
    "  --no-wait                 when all rungs are blocked, exit 3; do not wait for a reset\n"
    "\n"
    "exit codes: 0 done, 1 error, 2 usage, 3 usage limit, 4 login error\n";

/* Used when there is no config file: the normal claude command. */
static const char BUILTIN_CONFIG[] =
    "[agents.claude]\nadapter = \"claude\"\nbin = \"claude\"\npool = \"anthropic\"\n"
    "vendor = \"anthropic\"\ndata_class = \"W\"\n"
    "[ladders]\ndefault = [\"claude:default\"]\n";

typedef struct cli_opts {
    bool print, no_wait;
    const char *dir, *name, *ladder, *config;
    int data_class;
    tt_approve approve;
    tt_str prompt;
} cli_opts;

static int usage_error(FILE *err, const char *fmt, const char *arg) {
    fputs("tagteam: ", err);
    fprintf(err, fmt, arg);
    fputs("\n\n", err);
    fputs(USAGE, err);
    return TT_EXIT_USAGE;
}

/* Parse the options. Returns -1 to go on, or an exit code. */
static int parse(int argc, char **argv, cli_opts *o, FILE *err) {
    bool options_done = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (options_done || a[0] != '-' || strcmp(a, "-") == 0) {
            if (o->prompt.len > 0)
                tt_str_appendz(&o->prompt, " ");
            tt_str_appendz(&o->prompt, a);
            continue;
        }
        if (strcmp(a, "--") == 0) {
            options_done = true;
            continue;
        }
        if (strcmp(a, "-p") == 0 || strcmp(a, "--print") == 0) {
            o->print = true;
            continue;
        }
        if (strcmp(a, "--no-wait") == 0) {
            o->no_wait = true;
            continue;
        }
        static const char *const with_value[] = {"-C", "--cd", "-n", "--name", "-l", "--ladder",
                                                 "--class", "--approve", "--config"};
        bool known = false;
        for (size_t k = 0; k < sizeof with_value / sizeof with_value[0]; k++)
            known = known || strcmp(a, with_value[k]) == 0;
        if (!known)
            return usage_error(err, "unknown option \"%s\"", a);
        if (i + 1 >= argc)
            return usage_error(err, "%s needs a value", a);
        const char *v = argv[++i];
        if (strcmp(a, "-C") == 0 || strcmp(a, "--cd") == 0)
            o->dir = v;
        else if (strcmp(a, "-n") == 0 || strcmp(a, "--name") == 0)
            o->name = v;
        else if (strcmp(a, "-l") == 0 || strcmp(a, "--ladder") == 0)
            o->ladder = v;
        else if (strcmp(a, "--config") == 0)
            o->config = v;
        else if (strcmp(a, "--class") == 0) {
            if (strcmp(v, "W") == 0)
                o->data_class = TT_CLASS_W;
            else if (strcmp(v, "C") == 0)
                o->data_class = TT_CLASS_C;
            else
                return usage_error(err, "--class must be W or C, not \"%s\"", v);
        } else if (tt_parse_approve(v, &o->approve) != TT_OK) {
            return usage_error(err, "--approve must be none, edits or all, not \"%s\"", v);
        }
    }
    return -1;
}

static int load_config(const cli_opts *o, tt_config *cfg, FILE *err) {
    const char *home = getenv("HOME");
    tt_str path, msg;
    tt_str_init(&path);
    tt_str_init(&msg);
    int rc;
    if (o->config != NULL) {
        rc = tt_config_load(cfg, o->config, home, &msg);
    } else if (tt_config_default_path(&path) == TT_OK &&
               (rc = tt_config_load(cfg, tt_str_cstr(&path), home, &msg)) != TT_ENOENT) {
        /* The default file exists: rc is its result. */
    } else {
        tt_str_clear(&msg);
        rc = tt_config_parse(cfg, BUILTIN_CONFIG, sizeof BUILTIN_CONFIG - 1, "built-in config",
                             home, &msg);
    }
    if (rc != TT_OK)
        fprintf(err, "tagteam: %s", tt_str_cstr(&msg));
    tt_str_free(&path);
    tt_str_free(&msg);
    return rc;
}

static void read_stdin(tt_str *out) {
    char buf[8192];
    ssize_t n;
    while ((n = read(0, buf, sizeof buf)) > 0)
        tt_str_append(out, buf, (size_t)n);
    while (out->len > 0 && (out->p[out->len - 1] == '\n' || out->p[out->len - 1] == '\r'))
        out->p[--out->len] = '\0';
}

int tt_cli_main(int argc, char **argv, FILE *out, FILE *err) {
    if (argc < 2) {
        fputs(USAGE, err);
        return TT_EXIT_USAGE;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        fprintf(out, "tagteam %s\n", TT_VERSION);
        return TT_EXIT_OK;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        fputs(USAGE, out);
        return TT_EXIT_OK;
    }

    cli_opts o;
    memset(&o, 0, sizeof o);
    o.dir = ".";
    o.data_class = -1;
    o.approve = TT_APPROVE_EDITS;
    tt_str_init(&o.prompt);
    int code = parse(argc, argv, &o, err);
    if (code >= 0)
        goto out;
    if (!o.print) {
        fputs("tagteam: the chat UI is not ready yet; use -p to run a task with no UI\n", err);
        code = TT_EXIT_USAGE;
        goto out;
    }
    if (o.prompt.len == 0 && !isatty(0))
        read_stdin(&o.prompt);
    if (o.prompt.len == 0) {
        code = usage_error(err, "%s needs a prompt", "-p");
        goto out;
    }

    tt_config cfg;
    if (load_config(&o, &cfg, err) != TT_OK) {
        tt_config_free(&cfg);
        code = TT_EXIT_ERROR;
        goto out;
    }
    tt_run_opts ro = {.cfg = &cfg, .dir = o.dir, .name = o.name, .ladder = o.ladder,
                      .prompt = tt_str_cstr(&o.prompt), .data_class = o.data_class,
                      .approve = o.approve, .out = out, .err = err, .no_wait = o.no_wait};
    code = tt_run_print(&ro);
    tt_config_free(&cfg);
out:
    tt_str_free(&o.prompt);
    return code;
}
