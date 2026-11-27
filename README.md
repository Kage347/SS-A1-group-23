# s3 · Subshells

`s3` is a Unix shell written in C for a paired Software Systems assignment at Imperial College London. This personal branch contains an AI-written study reference for Task 6. The lecturer supplied the scaffold and examples. Hanns Lim implemented the original foreground commands and file redirection. The subshell feature builds on the reviewed AI-written references for directory changes, pipelines and batches. [Assignment §6](https://sarimbaig01.github.io/elec50014/Docs/Assignment1.html#p6) · [Hanns’s implementation](https://github.com/Kage347/SS-A1-group-23/commit/5caf45f4db22727152ff443a6cd8f7b3d04ed9e6) · [Task 5 baseline](https://github.com/Kage347/SS-A1-group-23/tree/0f72a1f4b7e41ad18d308fc83bb1887b1da466f1)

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

Run `./s3` for an interactive prompt. With `-c`, the command comes from one argument and stdin remains available to its programs. For example, `printf 'final byte' | ./s3 -c 'cat'` writes those ten bytes without adding a prompt or newline. The exit status comes from the final batch item and, for a pipeline, its final stage. An empty item leaves the preceding status intact.

## How a group runs

An unquoted opening parenthesis starts a group at a stage boundary. The outer shell keeps the body together, including its semicolons, pipes and quotes. It forks a stage, connects its streams, and uses `execvp` to start another copy of `s3` with that body as an argument. The new shell runs the same batch parser once. Its working directory persists across the commands in the group. Changes to it, changes to `cd -` history, and `exit` affect that child shell. Sibling groups start from the enclosing shell’s state. [Batch parser and pipeline launcher](s3main.c)

Directory history is a directory file descriptor, so a group can use the parent's previous directory even if its pathname has changed. The child keeps its own copy across the shell-to-shell exec and restores close-on-exec before launching ordinary programs. The parent keeps its original history descriptor. To find itself after a directory change, `s3` resolves its executable path at startup on macOS and uses `/proc/self/exe` on Linux. [Subshell launch and history transfer](s3.c)

For `yes | (cat) | head -n 1; echo after`, the outer shell starts three stages. The middle shell passes its stdin and stdout to `cat`. Once `head` has read one line and exits, a subsequent write by `cat` receives `SIGPIPE`. The middle shell reaps `cat` and exits, closing its remaining read end of the first pipe. The next write by `yes` then receives `SIGPIPE`. The parent reaps all three stages before running `echo after`.

## Verify

Use Python 3 and an ordinary user account for the permissions suite. The tests create temporary fixtures. The Task 5 lecturer example needs `tac` or `gtac` on `PATH`.

```sh
python3 -B tests/task6_subshells.py ./s3
python3 -B tests/task5_batches.py ./s3
python3 -B tests/task4_pipes.py ./s3
python3 -B tests/task3_reference.py ./s3
python3 -B tests/task3_deep.py ./s3
python3 -B tests/task3_permissions.py ./s3
```

## Scope

A group occupies one stage. Multiple sibling groups and one file redirection after a group are supported. Parentheses inside single or double quotes are literal characters. An empty group does nothing. Unmatched or nested parentheses produce a diagnostic. Earlier completed batch items keep their effects.

The command line uses a 1,024-byte buffer, with up to 127 tokens per simple command and one file redirection written with a separate operator. Leading, repeated and trailing semicolons are allowed. Quoting groups literal text. Backslash escapes, expansions, job control and nested subshells are outside this reference.
