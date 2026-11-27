# s3 · Batched commands

`s3` is a Unix shell written in C for a paired Software Systems assignment at Imperial College London. This personal branch is an AI-written study reference for Task 5. The lecturer supplied the scaffold and assignment examples. Hanns Lim implemented the original commands and file redirection. This version builds on the reviewed AI-written directory and pipeline references. [Assignment §5](https://sarimbaig01.github.io/elec50014/Docs/Assignment1.html#p5) · [Hanns’s implementation](https://github.com/Kage347/SS-A1-group-23/commit/5caf45f4db22727152ff443a6cd8f7b3d04ed9e6) · [Task 4 starting point](https://github.com/Kage347/SS-A1-group-23/tree/83c157f223eec12361d9d2e5a4bd7bd8cffe671b)

## Build and try the lecturer’s example

Run these commands in your usual shell from the checkout. The example needs `tac` on `PATH`. On the macOS test machine, Homebrew supplied GNU `tac` at `/opt/homebrew/bin/tac`.

```sh
cc -std=c11 -Wall -Wextra -Wpedantic -Werror s3main.c s3.c -o s3
binary="$PWD/s3"
demo=$(mktemp -d)
mkdir "$demo/txt"
printf '%s\n' pear apple plum apple > "$demo/txt/phrases.txt"
(cd "$demo" && LC_ALL=C "$binary")
```

Enter these lines at the `s3` prompt.

```sh
mkdir results ; cat txt/phrases.txt | sort | tac > results/rev_sort_phr.txt ; echo "Processing complete."
cat results/rev_sort_phr.txt
exit
```

The batch prints `Processing complete.` once. The next command prints `plum`, `pear`, `apple` and `apple` on four separate lines. Repeat the batch in the same fixture and `mkdir` reports that `results` exists. The pipeline still replaces the file and the confirmation still prints.

## Execution order

`run_batch` splits a line at unquoted separators. Each `|` adds a stage to the current pipeline. A `;` or the end of the line sends that item to `run_item`. The existing `launch_pipeline` starts every stage before `wait_for_stages` waits for each child PID. The next item therefore sees the completed pipeline’s file writes, even if its last stage finished first. Runtime errors in one item leave the loop free to run the next. [Batch loop and pipeline executor](s3main.c)

A standalone `cd` updates the parent shell, so later items use its new working directory. Standalone `exit` ends the batch and shell immediately. Inside a pipeline, either built-in acts only in its child. A single- or double-quoted fragment contributes literal characters to one argument. For example, `mkdir "two words;one"; echo done` creates one directory. [Argument parsing and built-ins](s3.c)

## Verification

Run the suites as an ordinary user with Python 3. The batch suite drives the compiled binary with temporary fixtures. Its ordering test holds an earlier pipeline stage open, allows the final stage to exit, then checks when the following command starts. [Batch acceptance tests](tests/task5_batches.py)

```sh
python3 -B tests/task5_batches.py ./s3
python3 -B tests/task4_pipes.py ./s3
python3 -B tests/task3_reference.py ./s3
python3 -B tests/task3_deep.py ./s3
python3 -B tests/task3_permissions.py ./s3
```

## Syntax and limits

Leading, repeated and trailing semicolons represent empty items and are ignored. An empty pipeline stage produces a diagnostic. An unmatched quote discards the unfinished item and the rest of that input line. Earlier completed items keep their effects.

The inherited line buffer is 1,024 bytes and each stage accepts up to 127 tokens including the command. A stage supports one file redirection with the operator written as a separate word. Quoting groups literal text. Backslash escapes, expansions and subshells are outside this reference.
