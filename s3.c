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

// Compact each argument in its original storage. run_batch has matched the quotes.
static void read_arguments(char *input, Stage *stage, bool *has_redirection)
{
    while (stage->argsc < MAX_ARGS - 1) {
        input += strspn(input, " \t");
        if (*input == '\0') {
            break;
        }
        char *word = input;
        char *out = word;
        bool quoted = false;
        while (*input != '\0' && *input != ' ' && *input != '\t') {
            if (*input == '\'' || *input == '"') {
                char quote = *input++;
                quoted = true;
                while (*input != quote) {
                    *out++ = *input++;
                }
                input++;
            } else {
                if (*input == '<' || *input == '>') {
                    *has_redirection = true;
                }
                *out++ = *input++;
            }
        }
        if (*input != '\0') {
            input++;  // Save the next position before terminating an unquoted word.
        }
        *out = '\0';
        if (!quoted && stage->redirect_index < 0 &&
            (strcmp(word, "<") == 0 || strcmp(word, ">") == 0 || strcmp(word, ">>") == 0)) {
            stage->redirect_index = stage->argsc;
        }
        stage->args[stage->argsc++] = word;
    }
    stage->args[stage->argsc] = NULL;
}

bool parse_stage(StageText input, Stage *stage, bool standalone)
{
    bool has_redirection = false;
    stage->argsc = 0;
    stage->redirect_index = -1;
    if (input.after_group != NULL) {
        stage->kind = SUBSHELL;
        // Keep the raw body as one string for the new shell's argument mode.
        stage->args[stage->argsc++] = input.text;
        read_arguments(input.after_group, stage, &has_redirection);
        if (stage->argsc == 1 || (stage->argsc == 3 && stage->redirect_index == 1)) {
            return true;
        }
        fputs("s3: expected one file redirection or a separator after ')'\n", stderr);
        return false;
    }
    read_arguments(input.text, stage, &has_redirection);

    if (stage->argsc == 0) {
        if (!standalone) {
            fputs("s3: syntax error: empty pipeline stage\n", stderr);
        }
        return standalone;  // An empty command line just prints another prompt.
    }

    const char *name = stage->args[0];
    if (strcmp(name, "cd") == 0) {
        stage->kind = BUILTIN_CD;
    } else if (strcmp(name, "exit") == 0) {
        stage->kind = BUILTIN_EXIT;
    } else {
        stage->kind = EXTERNAL_COMMAND;
    }

    // Standalone built-ins receive their original arguments, as in Task 3.
    if (!has_redirection || (standalone && stage->kind != EXTERNAL_COMMAND)) {
        return true;
    }
    if (stage->redirect_index > 0 && stage->redirect_index + 1 < stage->argsc) {
        return true;
    }
    fputs("s3: syntax error near redirection symbol\n", stderr);
    return false;
}

// The caller transfers ownership of fd, even when dup2 fails.
void connect_stream(int fd, int stream)
{
    if (fd == stream) {
        return;
    }
    if (dup2(fd, stream) < 0) {
        perror("dup2");
        _exit(1);
    }
    close(fd);
}

static void redirect_stage(Stage *stage)
{
    int index = stage->redirect_index;
    const char *op = stage->args[index];
    int stream = STDIN_FILENO;
    int flags = O_RDONLY;
    if (strcmp(op, "<") != 0) {
        stream = STDOUT_FILENO;
        flags = O_WRONLY | O_CREAT;
        flags |= strcmp(op, ">>") == 0 ? O_APPEND : O_TRUNC;
    }
    int fd = open(stage->args[index + 1], flags, 0644);
    if (fd < 0) {
        perror("open");
        _exit(1);
    }
    connect_stream(fd, stream);
    stage->args[index] = NULL;
    stage->argsc = index;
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
    if (stage->redirect_index >= 0) {
        redirect_stage(stage);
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
