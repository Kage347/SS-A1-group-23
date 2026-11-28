# s3 · Quote-aware filename globbing

`s3` is a Unix shell written in C for a paired Software Systems assignment at Imperial College London. This personal branch is an AI-written study reference for filename globbing, the second Section 8 extension. The lecturer supplied the scaffold and examples. Hanns Lim implemented the original foreground commands and file redirection. This extension builds on the reviewed AI-written references for directory changes, pipelines, batches, nested subshells and combined input/output redirection. [Assignment §8](https://sarimbaig01.github.io/elec50014/Docs/Assignment1.html#p8) · [Hanns’s implementation](https://github.com/Kage347/SS-A1-group-23/commit/5caf45f4db22727152ff443a6cd8f7b3d04ed9e6) · [Combined-redirection baseline](https://github.com/Kage347/SS-A1-group-23/commit/129ce4b47bf2f66e8c1354b55302d839ebb7efd8)

## Build and try it

Start in the checkout on macOS or Linux. The outer single quotes pass the command string intact to `s3 -c`, so the wildcard expansion happens in `s3`.

```sh
cc -std=c11 -Wall -Wextra -Wpedantic -Werror *.c -o s3
shell="$PWD/s3"
fixture=$(mktemp -d "${TMPDIR:-/tmp}/s3-glob.XXXXXX")
touch "$fixture/raw*1.txt" "$fixture/raw*2.txt" "$fixture/rawX1.txt" "$fixture/raw*12.txt"
(cd "$fixture" && LC_ALL=C "$shell" -c 'printf "<%s>\n" "raw*"?.txt "*.txt" none-?.zzz')
```

Each line of stdout shows one argument between angle brackets.

```text
<raw*1.txt>
<raw*2.txt>
<*.txt>
<none-?.zzz>
```

The quoted star in `"raw*"?.txt` matches an actual star in the name. The unquoted question mark matches one character, so the two-digit suffix in `raw*12.txt` is too long.

## Filename expansion

- In a command name or argument, including an argument to `cd`, an unquoted `*` matches zero or more characters and an unquoted `?` matches one. A wildcard stays within its path component. Matching a leading dot requires a literal dot at the start of that component. For example, `logs/*/run?.txt` skips hidden directories under `logs`.
- Single and double quotes protect just the characters they enclose. Brackets and backslashes are literal characters. A pattern with no matches contributes its original word after quote removal.
- Each word expands in place. Its matches are sorted (the examples use `LC_ALL=C`). Separate words retain their order and may contribute the same pathname twice. Each matched pathname stays one argument, including embedded spaces, quotes or shell punctuation.
- Expansion happens when the command is about to run. Earlier `cd` and file creation in the same batch or subshell affect its matches. Syntax checking a group body leaves lookup to the executing shell.
- Redirection targets remain literal. In `echo mark > *.log`, the destination is a file named `*.log`, regardless of other logs in the directory.

## Combined redirection example

Use the same shell and fixture to reproduce the lecturer’s example.

```sh
printf '%s\n' pear Apple apple Apple > "$fixture/unsorted.txt"
printf '%s\n' 'This longer line should disappear completely.' > "$fixture/sorted.txt"
printf '%s\n' Apple Apple apple pear > "$fixture/expected.txt"
(cd "$fixture" && LC_ALL=C "$shell" -c 'sort < unsorted.txt > sorted.txt')
cmp "$fixture/expected.txt" "$fixture/sorted.txt"
```

Both `s3` and `cmp` finish silently on success. The file contains exactly `Apple\nApple\napple\npear\n` (each `\n` represents one newline).

## Redirection rules

Each stage accepts one input file (`<`) and one output file (`>` truncates, `>>` appends) in either order. Write each operator as a separate word. Single or double quotes preserve operator characters, so `echo ">"` prints a literal greater-than sign. In `sort < "in > file" -r > "out < file"`, the quoted names each identify one file and `sort` receives `-r`. Ordinary arguments retain their order wherever redirections appear.

The shell checks the whole pipeline, including group bodies, before opening its files. Missing filenames and repeated redirections for the same stream are syntax errors. Within each stage, files open from left to right. If `missing` does not exist, `touch ran < missing > saved` leaves `saved` alone. With `touch ran > saved < missing`, the shell creates or truncates `saved` first. Both commands stop before `touch` runs.

Files override the corresponding pipe connections on a stage. A parenthesised group takes its redirections after its closing parenthesis. For a standalone `cd` or `exit`, the shell opens the files before running the built-in. Relative filenames on `cd` resolve in the directory being left, and subsequent commands use the shell’s original streams.

## How a group runs

To see which shell resumes after an inner `exit`, run this from the checkout after building. It prints `inner`, `outer` and `parent` on successive lines.

```sh
./s3 -c '((echo inner; exit; echo unreachable); echo outer); echo parent'
```

Run `./s3` for an interactive prompt. With `-c`, the command comes from one argument and stdin remains available to its programs. For example, `printf 'final byte' | ./s3 -c 'cat'` writes those ten bytes without adding a prompt or newline. The exit status comes from the final batch item and, for a pipeline, its final stage. An empty item leaves the preceding status intact.

An unquoted opening parenthesis starts a group at a stage boundary. The parser counts unquoted opening and closing parentheses. When the depth returns to zero, it has found the end of this shell’s group. It preserves the body, including inner parentheses, pipes and semicolons, for the child to parse.

The shell forks a stage, connects its streams and uses `execvp` to start another copy of `s3` with the body as an argument. The child applies the same parser to any nested group. Each shell inherits its enclosing shell’s working directory and history. A `cd` persists across commands in that shell, and an `exit` there returns control to its parent. [Batch parser and pipeline launcher](s3main.c)

Directory history is a directory file descriptor, so a group can use the parent's previous directory even if its pathname has changed. The child keeps its own copy across the shell-to-shell exec and restores close-on-exec before launching ordinary programs. The parent keeps its original history descriptor. To find itself after a directory change, `s3` resolves its executable path at startup on macOS and uses `/proc/self/exe` on Linux. [Subshell launch and history transfer](s3.c)

For `yes | (cat) | head -n 1; echo after`, the outer shell starts three stages. The middle shell passes its stdin and stdout to `cat`. Once `head` has read one line and exits, a subsequent write by `cat` receives `SIGPIPE`. The middle shell reaps `cat` and exits, closing its remaining read end of the first pipe. The next write by `yes` then receives `SIGPIPE`. The parent reaps all three stages before running `echo after`.

## Verify

Use Python 3 and an ordinary user account for the permissions suite. The tests create temporary fixtures. The Task 5 lecturer example needs `tac` or `gtac` on `PATH`.

```sh
python3 -B tests/task8_globbing.py ./s3
python3 -B tests/task8_redirection.py ./s3
python3 -B tests/task7_nested.py ./s3
python3 -B tests/task6_subshells.py ./s3
python3 -B tests/task5_batches.py ./s3
python3 -B tests/task4_pipes.py ./s3
python3 -B tests/task3_reference.py ./s3
python3 -B tests/task3_deep.py ./s3
python3 -B tests/task3_permissions.py ./s3
python3 -B tests/task12_reconstructed.py ./s3
```

## Scope

A group occupies one stage. Multiple sibling groups can share a command line. Parentheses inside single or double quotes are literal characters. An empty group does nothing. Unmatched parentheses produce a diagnostic. Nesting depth is limited by the input length and available OS resources. Earlier completed batch items keep their effects.

The command line uses a 1,024-byte buffer, with up to 127 tokens per simple command, including redirection operators and their filenames. After globbing, a simple command may pass up to 127 arguments, counting the command name, fixed arguments and matches together. Exceeding that limit produces a diagnostic before the command opens its redirection files. Leading, repeated and trailing semicolons are allowed. Brace and variable expansion, backslash escape syntax and job control are outside this reference.
