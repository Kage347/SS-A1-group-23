"""Black-box combined redirection checks. Optionally compare the lecturer example with Task 7."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from task4_pipes import check, equal
from task6_subshells import Suite


UNSORTED = b"pear\nApple\nbanana\nApple\nZebra\n"
SORTED = b"Apple\nApple\nZebra\nbanana\npear\n"
REVERSE_SORTED = b"pear\nbanana\nZebra\nApple\nApple\n"
SENTINEL = b"previous contents are deliberately longer than the sorted file\n"
LECTURER = "sort < unsorted.txt > sorted.txt"


class RedirectionSuite(Suite):
    def command(self, root, text, data=b"", status=0):
        return self.run_mode([str(self.binary), "-c", text], root, data, status)

    def lecturer_example(self, root, baseline):
        (root / "unsorted.txt").write_bytes(UNSORTED)
        output = root / "sorted.txt"
        if baseline:
            output.write_bytes(SENTINEL)
            streams = self.run_mode([str(baseline), "-c", LECTURER], root, b"")
            equal(streams, (SORTED, b""), "Task 7 wrote the sorted bytes to stdout")
            equal(output.read_bytes(), SENTINEL, "Task 7 left the output file untouched")

        for command in (LECTURER, "sort > sorted.txt < unsorted.txt"):
            output.write_bytes(SENTINEL)
            equal(self.command(root, command), (b"", b""), command)
            equal(output.read_bytes(), SORTED, "truncating output in either order")
        for command in ("sort < unsorted.txt >> sorted.txt", "sort >> sorted.txt < unsorted.txt"):
            output.write_bytes(b"prefix\n")
            equal(self.command(root, command), (b"", b""), command)
            equal(output.read_bytes(), b"prefix\n" + SORTED, "appending in either order")

    def words_and_quotes(self, root):
        (root / "in > file").write_bytes(UNSORTED)
        command = 'sort < "in > file" -r > "out < file"'
        equal(self.command(root, command), (b"", b""), command)
        equal((root / "out < file").read_bytes(), REVERSE_SORTED, "option after input filename")
        equal(self.command(root, "echo one > saved two"), (b"", b""), "redirected echo")
        equal((root / "saved").read_bytes(), b"one two\n", "argument order after removing redirects")
        equal(self.command(root, 'echo ">"'), (b">\n", b""), "quoted standalone operator")

    def failures_and_order(self, root):
        saved = root / "saved"
        cases = [
            ("sort > saved <", 2, b"KEEP\n"),
            ("touch ran < missing > saved", 1, b"KEEP\n"),
            ("touch ran > saved < missing", 1, b""),
            ("touch ran > saved >> other", 2, b"KEEP\n"),
            ("touch ran > saved < missing < other", 2, b"KEEP\n"),
            ("((touch ran >)) > saved", 2, b"KEEP\n"),
            ("echo bad > saved | (touch ran <)", 2, b"KEEP\n"),
        ]
        for command, status, expected in cases:
            saved.write_bytes(b"KEEP\n")
            for name in ("ran", "missing", "other"):
                check(not (root / name).exists(), f"unexpected existing fixture: {name}")
            stdout, stderr = self.command(root, command, status=status)
            equal(stdout, b"", command)
            if status == 2:
                check(any(word in stderr.lower() for word in (b"syntax", b"redirection", b"redirect")),
                      f"{command}: expected a syntax diagnostic, got {stderr!r}")
            else:
                check(b"no such file" in stderr.lower(), f"{command}: expected a missing-file diagnostic")
            equal(saved.read_bytes(), expected, command)
            check(not (root / "ran").exists(), f"{command}: touch ran")
            check(not (root / "other").exists(), f"{command}: created other")

        saved.write_bytes(b"KEEP\n")
        stdout, stderr = self.command(root, "touch ran < missing > saved; echo after")
        equal(stdout, b"after\n", "next batch item runs after open failure")
        check(b"no such file" in stderr.lower(), "missing input diagnostic in batch")
        equal(saved.read_bytes(), b"KEEP\n", "batch recovery kept saved")
        check(not (root / "ran").exists(), "failed batch item executed touch")

    def parent_builtins(self, root):
        work = root / "work"
        work.mkdir()
        (root / "input").write_bytes(b"redirected input\n")
        original = b"shell stdin\x00without final newline"
        command = "cd work < input > log; /bin/pwd; cat"
        equal(self.command(root, command, data=original), (os.fsencode(work) + b"\n" + original, b""),
              "parent cd persists and following commands inherit original stdin and stdout")
        equal((root / "log").read_bytes(), b"", "log opened before changing directory")
        check(not (work / "log").exists(), "log appeared after changing directory")

        stdout, stderr = self.command(root, "exit < missing; echo survived")
        equal(stdout, b"survived\n", "redirection failure prevents exit")
        check(b"no such file" in stderr.lower(), "failed exit redirection diagnostic")

    def pipes_and_groups(self, root):
        payload = bytes(range(256)) * 16384 + b"\x00end\xff"
        (root / "payload").write_bytes(payload)
        stdout, stderr = self.command(root, "((cat)) < payload > captured | wc -c; echo after")
        equal(stderr, b"", "group pipeline stderr")
        # BSD wc may pad its count on the left.
        equal(stdout.lstrip(b" \t"), b"0\nafter\n", "downstream EOF and completed batch")
        check((root / "captured").read_bytes() == payload, f"group must copy all {len(payload)} bytes")

        command = "echo ignored | sort > stage < unsorted | cat; echo returned"
        (root / "unsorted").write_bytes(UNSORTED)
        equal(self.command(root, command), (b"returned\n", b""), "both pipes overridden in middle stage")
        equal((root / "stage").read_bytes(), SORTED, "middle stage used file input and output")

    def interactive(self, root):
        (root / "input").write_bytes(UNSORTED)
        with self.terminal(root) as (terminal, _):
            prompt = f"[{root} s3]$ "
            equal(terminal.command("sort < input > output"), ([], prompt), "interactive redirection")
            equal(terminal.command("cat output"), (SORTED.decode().splitlines(), prompt), "next prompt and bytes")
            equal(terminal.exit(), 0, "interactive session exit")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--baseline", type=Path, help="Task 7 binary for the before-and-after example")
    parser.add_argument("--timeout", type=float, default=6.0)
    args = parser.parse_args()
    binary = args.binary.resolve()
    baseline = args.baseline.resolve() if args.baseline else None
    for path in (binary, baseline):
        if path is not None and not (path.is_file() and os.access(path, os.X_OK)):
            parser.error(f"not executable: {path}")
    if args.timeout <= 0:
        parser.error("--timeout must be positive")

    with tempfile.TemporaryDirectory(prefix="s3-redirection-") as temporary:
        root = Path(temporary).resolve()
        (root / "home").mkdir()
        suite = RedirectionSuite(binary, root, args.timeout)
        cases = [(suite.lecturer_example, (baseline,)), (suite.words_and_quotes, ()),
                 (suite.failures_and_order, ()), (suite.parent_builtins, ()),
                 (suite.pipes_and_groups, ()), (suite.interactive, ())]
        failures = 0
        for case, arguments in cases:
            directory = root / case.__name__
            directory.mkdir()
            try:
                case(directory, *arguments)
                print("PASS", case.__name__)
            except (AssertionError, OSError, subprocess.SubprocessError) as error:
                print("FAIL", case.__name__, "-", error)
                failures += 1
        print(f"{len(cases) - failures}/{len(cases)} combined redirection groups passed.")
        return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
