#define _XOPEN_SOURCE 700
#include "s3.h"
#include <limits.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

void construct_shell_prompt(void)
{
    // On macOS, getcwd allocates enough space for the full physical path.
    char *cwd = getcwd(NULL, 0);
    if (cwd != NULL) {
        printf("[%s s3]$ ", cwd);
        free(cwd);
    } else {
        fputs("[? s3]$ ", stdout);
    }
    fflush(stdout);
}

int open_current_directory(void)
{
#ifdef O_SEARCH
    int fd = open(".", O_SEARCH | O_DIRECTORY | O_CLOEXEC);
#else
    int fd = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
    // A pipeline may replace any standard stream, even one closed at startup.
    if (fd >= 0 && fd <= STDERR_FILENO) {
        int history_fd = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        close(fd);
        return history_fd;
    }
    return fd;
}

int run_cd(char *args[], int argsc, int *previous_fd)
{
    if (argsc > 2) {
        fputs("cd: too many arguments\n", stderr);
        return 1;
    }
    const char *target = args[ARG_1];
    bool use_previous = target != NULL && strcmp(target, "-") == 0;
    if (target == NULL) {
        target = getenv("HOME");
        if (target == NULL || target[0] == '\0') {
            fputs("cd: HOME is unset or empty\n", stderr);
            return 1;
        }
    } else if (use_previous && *previous_fd < 0) {
        fputs("cd: previous directory unavailable\n", stderr);
        return 1;
    }

    int departing_fd = open_current_directory();
    int result = use_previous ? fchdir(*previous_fd) : chdir(target);
    if (result == -1) {
        perror("cd");
        if (departing_fd >= 0) {
            close(departing_fd);
        }
        return 1;
    }

    // If opening the directory we left failed, -1 clears the older history.
    if (*previous_fd >= 0) {
        close(*previous_fd);
    }
    *previous_fd = departing_fd;
    return 0;
}

void read_command_line(char line[])
{
    construct_shell_prompt();

    ///See man page of fgets(...)
    if (fgets(line, MAX_LINE, stdin) == NULL)
    {
        if (feof(stdin)) {
            exit(EXIT_SUCCESS);
        }
        perror("fgets failed");
        exit(1);
    }
    line[strcspn(line, "\n")] = '\0';
}

typedef enum { ARGUMENT, INPUT_FILE, OUTPUT_FILE, APPEND_FILE, INVALID_OPERATOR } WordKind;

typedef struct {
    char *text;
    WordKind kind;
} Word;

// Remove quotes in place, retaining whether an angle bracket was shell syntax.
static Word next_word(char **cursor)
{
    char *input = *cursor + strspn(*cursor, " \t");
    if (*input == '\0') {
        return (Word){NULL, ARGUMENT};
    }
    char *word = input;
    char *out = word;
    bool has_operator = false;
    bool quoted = false;
    while (*input != '\0' && *input != ' ' && *input != '\t') {
        if (*input == '\'' || *input == '"') {
            char quote = *input++;
            quoted = true;
            while (*input != quote) {  // run_batch has already matched the quotes.
                *out++ = *input++;
            }
            input++;
        } else {
            if (*input == '<' || *input == '>') {
                has_operator = true;
            }
            *out++ = *input++;
        }
    }
    *cursor = *input == '\0' ? input : input + 1;
    *out = '\0';
    WordKind kind = ARGUMENT;
    if (has_operator) {
        if (!quoted && strcmp(word, "<") == 0) {
            kind = INPUT_FILE;
        } else if (!quoted && strcmp(word, ">") == 0) {
            kind = OUTPUT_FILE;
        } else if (!quoted && strcmp(word, ">>") == 0) {
            kind = APPEND_FILE;
        } else {
            kind = INVALID_OPERATOR;
        }
    }
    return (Word){word, kind};
}

static bool add_redirection(Stage *stage, WordKind kind, Word filename)
{
    if (kind == INVALID_OPERATOR || filename.text == NULL || filename.kind != ARGUMENT) {
        fputs("s3: syntax error: redirection requires a separate operator and filename\n", stderr);
        return false;
    }
    int stream = kind == INPUT_FILE ? STDIN_FILENO : STDOUT_FILENO;
    for (size_t i = 0; i < stage->redirection_count; i++) {
        if (stage->redirections[i].stream == stream) {
            fputs("s3: syntax error: duplicate redirection for the same stream\n", stderr);
            return false;
        }
    }
    int flags = O_RDONLY;
    if (stream == STDOUT_FILENO) {
        flags = O_WRONLY | O_CREAT | (kind == APPEND_FILE ? O_APPEND : O_TRUNC);
    }
    stage->redirections[stage->redirection_count++] = (Redirection){filename.text, stream, flags};
    return true;
}

bool parse_stage(StageText input, Stage *stage, bool standalone)
{
    bool group = input.after_group != NULL;
    char *cursor = group ? input.after_group : input.text;
    if (group) {
        stage->kind = SUBSHELL;
        stage->args[stage->argsc++] = input.text;
    }

    size_t tokens = 0;
    for (Word word = next_word(&cursor); word.text != NULL; word = next_word(&cursor)) {
        tokens += word.kind == ARGUMENT ? 1 : 2;
        if (tokens >= MAX_ARGS) {
            fputs("s3: too many tokens in command\n", stderr);
            return false;
        }
        if (word.kind != ARGUMENT) {
            if (!add_redirection(stage, word.kind, next_word(&cursor))) {
                return false;
            }
        } else if (group) {
            fputs("s3: expected a file redirection or a separator after ')'\n", stderr);
            return false;
        } else {
            stage->args[stage->argsc++] = word.text;
        }
    }
    stage->args[stage->argsc] = NULL;
    if (group) {
        return true;
    }
    if (stage->argsc == 0) {
        if (stage->redirection_count != 0) {
            fputs("s3: syntax error: redirection without a command\n", stderr);
            return false;
        }
        if (!standalone) {
            fputs("s3: syntax error: empty pipeline stage\n", stderr);
        }
        return standalone;
    }

    const char *name = stage->args[0];
    if (strcmp(name, "cd") == 0) {
        stage->kind = BUILTIN_CD;
    } else if (strcmp(name, "exit") == 0) {
        stage->kind = BUILTIN_EXIT;
    } else {
        stage->kind = EXTERNAL_COMMAND;
    }
    return true;
}

// Consume fd even on error. An open or pipe can already have installed it on stream.
bool connect_stream(int fd, int stream)
{
    if (fd == stream) {
        return true;
    }
    int result;
    do {
        result = dup2(fd, stream);
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
        perror("dup2");
    }
    close(fd);
    return result >= 0;
}

static bool apply_redirection(const Redirection *redirection)
{
    int fd = open(redirection->path, redirection->flags, 0644);
    if (fd < 0) {
        fprintf(stderr, "s3: open: %s: %s\n", redirection->path, strerror(errno));
        return false;
    }
    return connect_stream(fd, redirection->stream);
}

int run_parent_builtin(Stage *stage, int *previous_fd)
{
    int backups[2];
    size_t saved = 0;
    for (size_t i = 0; i < stage->redirection_count; i++) {
        const Redirection *redirection = &stage->redirections[i];
        // Backups must not occupy a closed standard stream.
        int backup = fcntl(redirection->stream, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        if (backup < 0 && errno != EBADF) {
            perror("s3: save stream");
            break;
        }
        if (!apply_redirection(redirection)) {
            if (backup >= 0) {
                close(backup);
            }
            break;
        }
        backups[saved++] = backup;
    }
    int status = 1;
    if (saved == stage->redirection_count) {
        if (stage->kind == BUILTIN_EXIT) {
            exit(0);
        }
        status = run_cd(stage->args, stage->argsc, previous_fd);
    }
    while (saved > 0) {
        saved--;
        int stream = stage->redirections[saved].stream;
        if (backups[saved] < 0) {
            close(stream);  // This stream was closed on entry.
        } else if (!connect_stream(backups[saved], stream)) {
            status = 1;
        }
    }
    return status;
}

static char *shell_executable;

bool init_shell_executable(void)
{
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(NULL, &size);
    char *path = malloc(size);
    if (path == NULL) {
        perror("s3: executable path");
        return false;
    }
    if (_NSGetExecutablePath(path, &size) != 0) {
        free(path);
        fputs("s3: could not locate the shell executable\n", stderr);
        return false;
    }
    shell_executable = realpath(path, NULL);
    free(path);
#elif defined(__linux__)
    static char path[] = "/proc/self/exe";
    if (access(path, X_OK) < 0) {
        perror("s3: executable path");
        return false;
    }
    shell_executable = path;
#else
    fputs("s3: executable lookup is unsupported on this platform\n", stderr);
    return false;
#endif

    if (shell_executable == NULL) {
        perror("s3: executable path");
        return false;
    }
    return true;
}

static _Noreturn void exec_subshell(char *body, int previous_fd)
{
    // Keep history across this exec. The new shell sets close-on-exec again.
    if (previous_fd >= 0) {
        int flags = fcntl(previous_fd, F_GETFD);
        if (flags < 0 || fcntl(previous_fd, F_SETFD, flags & ~FD_CLOEXEC) < 0) {
            perror("s3: inherit subshell history");
            _exit(1);
        }
    }

    char descriptor[32];
    snprintf(descriptor, sizeof descriptor, "%d", previous_fd);
    char *arguments[] = {
        shell_executable, "--subshell", descriptor, body, NULL
    };
    execvp(shell_executable, arguments);
    perror("s3: subshell exec");
    _exit(127);
}

bool restore_history(const char *argument, int *previous_fd)
{
    if (strcmp(argument, "-1") == 0) {
        *previous_fd = -1;
        return true;
    }

    char *end;
    errno = 0;
    long descriptor = strtol(argument, &end, 10);
    if (argument[0] < '0' || argument[0] > '9' || *end != '\0' ||
        errno == ERANGE || descriptor > INT_MAX) {
        fputs("s3: invalid subshell directory descriptor\n", stderr);
        return false;
    }

    struct stat information;
    if (fstat((int)descriptor, &information) < 0) {
        perror("s3: restore subshell history");
        return false;
    }
    if (!S_ISDIR(information.st_mode)) {
        fputs("s3: subshell history is not a directory\n", stderr);
        return false;
    }
    int flags = fcntl((int)descriptor, F_GETFD);
    if (flags < 0 || fcntl((int)descriptor, F_SETFD, flags | FD_CLOEXEC) < 0) {
        perror("s3: protect subshell history");
        return false;
    }
    *previous_fd = (int)descriptor;
    return true;
}

_Noreturn void execute_child(Stage *stage, int previous_fd)
{
    // File redirection overrides the pipe connection for that stream.
    for (size_t i = 0; i < stage->redirection_count; i++) {
        if (!apply_redirection(&stage->redirections[i])) {
            _exit(1);
        }
    }
    if (stage->kind == SUBSHELL) {
        exec_subshell(stage->args[0], previous_fd);
    }
    if (stage->kind == BUILTIN_CD) {
        _exit(run_cd(stage->args, stage->argsc, &previous_fd));
    }
    if (stage->kind == BUILTIN_EXIT) {
        _exit(0);
    }
    execvp(stage->args[0], stage->args);
    fprintf(stderr, "s3: execvp %s: %s\n", stage->args[0], strerror(errno));
    _exit(1);
}
