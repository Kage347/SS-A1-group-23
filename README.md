# s3 · Nested subshells

`s3` is a Unix shell written in C for a paired Software Systems assignment at Imperial College London. This personal branch contains an AI-written study reference for Task 7. The lecturer supplied the scaffold and examples. Hanns Lim implemented the original foreground commands and file redirection. Task 7 extends the reviewed AI-written references for directory changes, pipelines, batches and single-level subshells. [Assignment §7](https://sarimbaig01.github.io/elec50014/Docs/Assignment1.html#p7) · [Hanns’s implementation](https://github.com/Kage347/SS-A1-group-23/commit/5caf45f4db22727152ff443a6cd8f7b3d04ed9e6) · [Task 6 baseline](https://github.com/Kage347/SS-A1-group-23/commit/ba3f6eb323c76a0fbbcc01893b14880c3c819c39)

## Build and try it

Run these commands from the checkout in your normal shell on macOS or Linux. The example substitutes a writable fixture for the lecturer’s `/var/log`.

```sh
cc -std=c11 -Wall -Wextra -Wpedantic -Werror *.c -o s3
shell="$PWD/s3"
fixture=$(mktemp -d "${TMPDIR:-/tmp}/s3-log.XXXXXX")
mkdir "$fixture/log"
printf '%s\n' plum apple pear apple > "$fixture/log/syslog"
(cd "$fixture" && LC_ALL=C "$shell" -c 'echo "Start processing..." ; (cd log ; cat syslog | sort > sorted_syslog.txt) ; echo "Finished writing sorted log." ; date ; /bin/pwd')
(cd "$fixture" && LC_ALL=C "$shell" -c '(cd log ; cat syslog) | sort | head')
```

The first command line prints both messages, the date and the original fixture directory. The group writes `log/sorted_syslog.txt`. The second prints `apple`, `apple`, `pear` and `plum` on separate lines.

To see which shell resumes after an inner `exit`, run this from the checkout after building. It prints `inner`, `outer` and `parent` on successive lines.

```sh
./s3 -c '((echo inner; exit; echo unreachable); echo outer); echo parent'
```

Run `./s3` for an interactive prompt. With `-c`, the command comes from one argument and stdin remains available to its programs. For example, `printf 'final byte' | ./s3 -c 'cat'` writes those ten bytes without adding a prompt or newline. The exit status comes from the final batch item and, for a pipeline, its final stage. An empty item leaves the preceding status intact.

## How a group runs

An unquoted opening parenthesis starts a group at a stage boundary. The parser counts unquoted opening and closing parentheses. When the depth returns to zero, it has found the end of this shell’s group. It preserves the body, including inner parentheses, pipes and semicolons, for the child to parse.

The shell forks a stage, connects its streams and uses `execvp` to start another copy of `s3` with the body as an argument. The child applies the same parser to any nested group. Each shell inherits its enclosing shell’s working directory and history. A `cd` persists across commands in that shell, and an `exit` there returns control to its parent. [Batch parser and pipeline launcher](s3main.c)

Directory history is a directory file descriptor, so a group can use the parent's previous directory even if its pathname has changed. The child keeps its own copy across the shell-to-shell exec and restores close-on-exec before launching ordinary programs. The parent keeps its original history descriptor. To find itself after a directory change, `s3` resolves its executable path at startup on macOS and uses `/proc/self/exe` on Linux. [Subshell launch and history transfer](s3.c)

For `yes | (cat) | head -n 1; echo after`, the outer shell starts three stages. The middle shell passes its stdin and stdout to `cat`. Once `head` has read one line and exits, a subsequent write by `cat` receives `SIGPIPE`. The middle shell reaps `cat` and exits, closing its remaining read end of the first pipe. The next write by `yes` then receives `SIGPIPE`. The parent reaps all three stages before running `echo after`.

## Verify

Use Python 3 and an ordinary user account for the permissions suite. The tests create temporary fixtures. The Task 5 lecturer example needs `tac` or `gtac` on `PATH`.

```sh
python3 -B tests/task7_nested.py ./s3
python3 -B tests/task6_subshells.py ./s3
python3 -B tests/task5_batches.py ./s3
python3 -B tests/task4_pipes.py ./s3
python3 -B tests/task3_reference.py ./s3
python3 -B tests/task3_deep.py ./s3
python3 -B tests/task3_permissions.py ./s3
```

## Scope

A group occupies one stage. Multiple sibling groups and one file redirection after a group are supported. Parentheses inside single or double quotes are literal characters. An empty group does nothing. Unmatched parentheses produce a diagnostic. Nesting depth is limited by the input length and available OS resources. Earlier completed batch items keep their effects.

The command line uses a 1,024-byte buffer, with up to 127 tokens per simple command and one file redirection written as a separate operator and filename at the end of the stage. Leading, repeated and trailing semicolons are allowed. Quoting groups literal text. Backslash escapes, expansions and job control are outside this reference.
