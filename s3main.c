#include "s3.h"
#include <locale.h>

static int wait_for_stages(const Stage stages[], size_t started)
{
    int last_status = 1;
    for (size_t i = 0; i < started; i++) {
        int status;
        pid_t result;
        do {
            result = waitpid(stages[i].pid, &status, 0);
        } while (result == -1 && errno == EINTR);
        if (result == -1) {
            perror("waitpid");
        } else if (i + 1 == started) {
            if (WIFEXITED(status)) {
                last_status = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                last_status = 128 + WTERMSIG(status);
            }
        }
    }
    return last_status;
}

// An early group could spawn grandchildren before a later pipe or fork fails.
// Hold those pipelines until the parent has successfully created every stage.
static bool prepare_launch_gate(const Stage stages[], size_t count, int gate[2])
{
    for (size_t i = 0; i + 1 < count; i++) {
        if (stages[i].kind == SUBSHELL) {
            if (pipe(gate) < 0) {
                perror("pipe");
                return false;
            }
            break;
        }
    }
    return true;
}

static void await_launch(const int gate[2])
{
    if (gate[0] >= 0) {
        close(gate[1]);  // Only the parent may hold the writer that signals release by EOF.
        char byte;
        ssize_t result;
        do {
            result = read(gate[0], &byte, 1);
        } while (result < 0 && errno == EINTR);
        if (result < 0) {
            perror("read");
            _exit(1);
        }
        close(gate[0]);
    }
}

static int launch_pipeline(Stage stages[], size_t count, int previous_fd)
{
    int gate[2] = {-1, -1};
    if (!prepare_launch_gate(stages, count, gate)) {
        return 1;
    }
    int input = -1;
    size_t started = 0;
    while (started < count) {
        int next[2] = {-1, -1};
        if (started + 1 < count && pipe(next) == -1) {
            perror("pipe");
            break;
        }

        pid_t pid = fork();
        if (pid == 0) {
            await_launch(gate);
            // An early reader exit should stop a writer even if s3 inherited SIGPIPE ignored.
            signal(SIGPIPE, SIG_DFL);
            if (next[0] >= 0) {
                // Close before dup2: this unused end can itself be descriptor 0.
                close(next[0]);
            }
            if (input >= 0 && !connect_stream(input, STDIN_FILENO)) {
                _exit(1);
            }
            if (next[1] >= 0 && !connect_stream(next[1], STDOUT_FILENO)) {
                _exit(1);
            }
            execute_child(&stages[started], previous_fd);
        }
        if (pid == -1) {
            perror("fork");
            if (next[0] >= 0) {
                close(next[0]);
                close(next[1]);
            }
            break;
        }

        stages[started].pid = pid;
        started++;
        if (input >= 0) {
            close(input);
        }
        if (next[1] >= 0) {
            close(next[1]);  // A parent-held writer would keep the next reader from EOF.
        }
        input = next[0];  // Retain just the read end needed for the next fork.
    }

    if (started < count) {
        if (input >= 0) {
            close(input);
        }
        // An incomplete pipeline can include a sleeping or blocked child.
        for (size_t i = 0; i < started; i++) {
            kill(stages[i].pid, SIGKILL);
        }
    }
    // Start all consumers before waiting: a producer can fill its pipe and block.
    if (gate[0] >= 0) {
        close(gate[0]);
        close(gate[1]);
    }
    int status = wait_for_stages(stages, started);
    return started == count ? status : 1;
}

// A NULL history pointer selects syntax checking without execution.
static int run_batch(char *line, int *previous_fd, StageText scratch[]);

static int run_item(StageText stage_text[], size_t count, int *previous_fd)
{
    Stage *stages = calloc(count, sizeof *stages);
    if (stages == NULL) {
        perror("calloc");
        return 1;
    }
    int status = 0;
    for (size_t i = 0; i < count; i++) {
        if (!parse_stage(stage_text[i], &stages[i], count == 1)) {
            status = 2;
            break;
        }
    }
    // A malformed body must not truncate a file on the group or a sibling stage.
    // All stage boundaries have been consumed, so nested scans can reuse stage_text.
    for (size_t i = 0; status == 0 && i < count; i++) {
        if (stages[i].kind == SUBSHELL) {
            char *body = strdup(stages[i].args[0]);
            if (body == NULL) {
                perror("strdup");
                status = 1;
            } else {
                status = run_batch(body, NULL, stage_text);
                free(body);
            }
        }
    }
    // Expand all stages before opening files or starting any part of the pipeline.
    for (size_t i = 0; previous_fd != NULL && status == 0 && i < count; i++) {
        if (!expand_stage_arguments(&stages[i])) {
            status = 1;
        }
    }
    if (status == 0 && previous_fd != NULL) {
        if (count == 1 && (stages[0].kind == BUILTIN_CD || stages[0].kind == BUILTIN_EXIT)) {
            status = run_parent_builtin(&stages[0], previous_fd);
        } else {
            status = launch_pipeline(stages, count, *previous_fd);
        }
    }
    for (size_t i = 0; i < count; i++) {
        free_stage_matches(&stages[i]);
    }
    free(stages);
    return status;
}

static int run_batch(char *line, int *previous_fd, StageText stages[])
{
    size_t count = 0;
    StageText current = {.text = line};
    size_t group_depth = 0;
    int status = 0;
    for (char *p = line; ; p++) {
        if (*p == '\'' || *p == '"') {
            p = strchr(p + 1, *p);
            if (p == NULL) {
                fputs("s3: unmatched quote\n", stderr);
                return 2;
            }
            continue;
        }
        if (*p == '(') {
            if (group_depth == 0) {
                if (current.after_group != NULL || p != current.text + strspn(current.text, " \t")) {
                    fputs("s3: expected a separator before '('\n", stderr);
                    return 2;
                }
                current.text = p + 1;
            }
            group_depth++;
            continue;
        }
        if (*p == ')') {
            if (group_depth == 0) {
                fputs("s3: unexpected ')'\n", stderr);
                return 2;
            }
            group_depth--;
            if (group_depth == 0) {
                // Leave inner parentheses intact for the child shell's own parser.
                *p = '\0';
                current.after_group = p + 1;
            }
            continue;
        }
        char separator = *p;
        if (group_depth != 0) {
            if (separator == '\0') {
                fputs("s3: missing ')'\n", stderr);
                return 2;
            }
            continue;  // The child shell will split its own batch and pipelines.
        }
        if (separator != '|' && separator != ';' && separator != '\0') {
            continue;
        }
        *p = '\0';
        stages[count++] = current;
        if (separator != '|') {
            // Empty semicolon items do not overwrite the last command's status.
            bool empty = count == 1 && current.after_group == NULL &&
                         current.text[strspn(current.text, " \t")] == '\0';
            if (!empty) {
                status = run_item(stages, count, previous_fd);
                if (previous_fd == NULL && status != 0) {
                    return status;
                }
            }
            count = 0;
        }
        if (separator == '\0') {
            return status;
        }
        current = (StageText){.text = p + 1};
    }
}

int main(int argc, char *argv[])
{
    setlocale(LC_COLLATE, "");
    setlocale(LC_CTYPE, "");
    char line[MAX_LINE];
    StageText stages[MAX_LINE];  // Each stage boundary consumes a character in the line.
    int previous_fd;
    char *command = NULL;
    if (argc == 4 && strcmp(argv[1], "--subshell") == 0) {
        if (!restore_history(argv[2], &previous_fd)) {
            return 2;
        }
        command = argv[3];
    } else {
        if (argc == 3 && strcmp(argv[1], "-c") == 0) {
            command = argv[2];
        } else if (argc != 1) {
            fputs("usage: s3 [-c command]\n", stderr);
            return 2;
        }
        previous_fd = open_current_directory();
    }
    if (!init_shell_executable()) {
        return 1;
    }
    // Keep foreground children waitable even if the launching process ignored SIGCHLD.
    signal(SIGCHLD, SIG_DFL);
    if (command != NULL) {
        if (strlen(command) >= sizeof line) {
            fputs("s3: command exceeds input limit\n", stderr);
            return 2;
        }
        // argv is writable. Reading the command here leaves stdin for its first stage.
        return run_batch(command, &previous_fd, stages);
    }
    while (1) {
        read_command_line(line);
        run_batch(line, &previous_fd, stages);
    }
}
