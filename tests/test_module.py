"""Exercise the real builtin in isolated shells, including a real PTY."""
import errno
import fcntl
import os
from pathlib import Path
import pty
import re
import select
import struct
import subprocess
import tempfile
import termios
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
SHELL = os.environ.get("ZSH_TEST_SHELL", str(ROOT / ".build/zsh/Src/zsh"))
MODULES = str(ROOT / ".build/modules")
LOAD = 'module_path=("$1"); shift; zmodload zmdown || exit; '
ENV = dict(os.environ, LC_ALL="C.UTF-8", TERM="xterm-256color")
ENV.pop("NO_COLOR", None)
SGR = re.compile(rb"\x1b\[[0-9;]*m")


def shell(code, *args, data=None, env=None):
    return subprocess.run([SHELL, "-dfc", LOAD + code, "zmdown-test", MODULES, *args],
                          input=data, capture_output=True, env=env or ENV, timeout=15)


def render(text, *options):
    return shell('zmdown "$@"', "--plain", *options, data=text.encode() if isinstance(text, str) else text)


class ModuleTests(unittest.TestCase):
    def good(self, text, *options):
        result = render(text, *options)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stderr, b"")
        return result.stdout.decode()

    def test_load_unload_and_features(self):
        p = shell('zmdown --version; zmodload -u zmdown || exit; '
                  '(( $+builtins[zmdown] == 0 )) || exit 9; '
                  'zmodload -F zmdown b:zmdown || exit; zmdown --text "**again**"')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn(b"0.1.0-dev", p.stdout)
        self.assertTrue(p.stdout.endswith(b"again\n"))

    def test_headings_paragraphs_and_inline(self):
        self.assertEqual(self.good("# Hello\n\nA **bold** and *emphasized*\nparagraph."),
                         "Hello\n\nA bold and emphasized paragraph.\n")
        self.assertEqual(self.good("Setext\n======\n\n***nested*** and file_name_part"),
                         "Setext\n\nnested and file_name_part\n")

    def test_lists_nested_ordered_and_tasks(self):
        self.assertEqual(self.good("- one\n  - nested\n- two"), "- one\n  - nested\n- two\n")
        self.assertEqual(self.good("3. three\n4. four"), "3. three\n4. four\n")
        self.assertEqual(self.good("- [x] done\n- [ ] pending"), "- [x] done\n- [ ] pending\n")
        self.assertEqual(self.good("- one\n\n- two"), "- one\n\n- two\n")

    def test_list_continuation(self):
        self.assertEqual(self.good("- one two three four five", "--width", "12"),
                         "- one two\n  three four\n  five\n")
        self.assertIn("- > quote", self.good("- > quote"))
        self.assertIn("> - item", self.good("> - item"))

    def test_quotes_and_rules(self):
        self.assertEqual(self.good("> first\n>\n> second"), "> first\n\n> second\n")
        self.assertEqual(self.good("---", "--width", "12"), "------------\n")

    def test_code_preserves_whitespace(self):
        self.assertEqual(self.good('```zsh\nprint "**literal**"\n  indented\n```'),
                         'zsh\n  print "**literal**"\n    indented\n')
        self.assertEqual(self.good("    a\n    b"), "  a\n  b\n")
        self.assertEqual(self.good("`` `literal` ``"), "`literal`\n")
        self.assertEqual(self.good("```\na\tb\n```"), "  a   b\n")

    def test_links_images_and_forward_references(self):
        self.assertEqual(self.good("A [reference][id].\n\n[id]: https://example.org"),
                         "A reference (https://example.org).\n")
        self.assertEqual(self.good("<https://example.org>"), "https://example.org\n")
        self.assertEqual(self.good("![A cat](cat.png)"), "[Image: A cat] (cat.png)\n")
        self.assertEqual(self.good("[label](target)", "--links", "hide"), "label\n")

    def test_entities_and_escapes(self):
        self.assertEqual(self.good(r"\*literal\* &amp; &#x754C; &NotEqualTilde;"), "*literal* & 界 ≂̸\n")
        self.assertEqual(self.good("[x](a?b=1&amp;c=2)"), "x (a?b=1&c=2)\n")
        self.assertEqual(self.good("&#0;"), "�\n")

    def test_breaks(self):
        self.assertEqual(self.good("one\ntwo\n\nthree  \nfour"), "one two\n\nthree\nfour\n")

    def test_table_layout_alignment_and_styles(self):
        text = "| Name | Value |\n| :--- | ---: |\n| **one** | 22 |\n| two | 300 |"
        self.assertEqual(self.good(text),
                         "+------+-------+\n| Name | Value |\n+------+-------+\n"
                         "| one  |    22 |\n| two  |   300 |\n+------+-------+\n")
        p = render(text, "--color", "always")
        self.assertIn(b"\x1b[0;1mone", p.stdout)
        self.assertEqual(SGR.sub(b"", p.stdout).decode(), self.good(text))

    def test_table_wrap_and_narrow_fallback(self):
        text = "| Key | Description |\n| --- | --- |\n| a | longer description of a |"
        for width in [1, 5, 10, 15, 20, 35]:
            out = self.good(text, "--width", str(width))
            self.assertTrue(all(len(line) <= width for line in out.splitlines()), out)
            compact = "".join(out.split()).replace("|", "").replace("+", "").replace("-", "")
            self.assertIn("longerdescriptionofa", compact)
        self.assertIn("Key: a", self.good(text, "--width", "10"))

    def test_dialect_switch(self):
        self.assertEqual(self.good("~~gone~~"), "gone\n")
        self.assertEqual(self.good("~~gone~~", "--dialect", "commonmark"), "~~gone~~\n")

    def test_unicode_width_and_combining_marks(self):
        self.assertEqual(self.good("**界界界**", "--width", "4"), "界界\n界\n")
        self.assertEqual(self.good("**ééé**", "--width", "2"), "éé\né\n")
        p = render("界", "--width", "1")
        self.assertEqual(p.returncode, 1)
        self.assertEqual(p.stdout, b"")
        self.assertIn(b"complete character", p.stderr)

    def test_terminal_controls_and_invalid_utf8(self):
        p = render(b"safe\x1b]52;c;payload\x07\x08\x00\xff")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertNotIn(b"\x1b", p.stdout)
        self.assertNotIn(b"\x07", p.stdout)
        self.assertIn(b"\\u001B", p.stdout)
        p.stdout.decode("utf-8", "strict")
        self.assertEqual(self.good("&#x1b;[31m"), "\\u001B[31m\n")
        self.assertIn("\\u009B", self.good("\u009b31m"))

    def test_raw_html_is_literal(self):
        self.assertIn("<b>x</b>", self.good("<b>x</b>"))
        self.assertIn("<script>", self.good("<script>not executed</script>"))

    def test_empty_incomplete_and_literal_shell_syntax(self):
        self.assertEqual(self.good(""), "")
        self.assertEqual(self.good("A **partial"), "A **partial\n")
        text = "$(print injected) ${HOME} `**literal**`"
        self.assertEqual(self.good(text), "$(print injected) ${HOME} **literal**\n")
        p = shell('zmdown --plain --text "$1"', "- **text**")
        self.assertEqual(p.stdout, b"- text\n")

    def test_scalar_assignment_preserves_newline_and_local_scope(self):
        p = shell('result=outer; f() { local result; '
                  'zmdown -v result --text "$1" || return; '
                  '[[ $result == $\'Hello\\n\' ]] || return 8; print -rn -- "$result"; }; '
                  'f "# Hello" || exit; [[ $result == outer ]]')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, b"Hello\n")
        p = shell('local result; zmdown --color always -v result --text "**Hi**"; print -rn -- "$result"')
        self.assertIn(b"\x1b[0;1mHi", p.stdout)

    def test_scalar_assignment_binary_shell_encoding(self):
        p = shell('zmdown --plain -v result --text "$1"; print -rn -- "$result"', "**界 é**")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, "界 é\n".encode())
        p = shell("zmdown --plain --text $'a\\0b'")
        self.assertEqual(p.stdout, "a�b\n".encode())

    def test_invalid_targets_and_failure_preserve_variable(self):
        for declaration in ["typeset -r result=before", "typeset -a result=(before)",
                            "typeset -i result=42", "typeset -U result=before",
                            "typeset -u result=before"]:
            # -U has no effect on an ordinary scalar; test that separately.
            if "-U" in declaration:
                continue
            p = shell(declaration + '; zmdown -v result --text hi; print -r -- "$?"')
            self.assertEqual(p.stdout, b"2\n", (declaration, p.stderr))
        for name in ["PATH", "reply[1]", "x[$(touch should-not-exist)]", "1bad"]:
            p = shell('zmdown -v "$1" --text hi', name)
            self.assertEqual(p.returncode, 2, p.stderr)
        p = shell('result=before; zmdown -v result --width 1 --text 界 2>/dev/null; '
                  '[[ $? == 1 && $result == before ]]')
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_files_and_stdin(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "- a 'file' 界.md"
            path.write_text("# File", encoding="utf-8")
            p = shell('zmdown --plain -- "$1"', str(path))
            self.assertEqual(p.stdout, b"File\n")
        p = shell('zmdown --plain -', data=b"# stdin")
        self.assertEqual(p.stdout, b"stdin\n")
        p = shell('zmdown "$1"', str(Path(temp) / "missing"))
        self.assertEqual(p.returncode, 1)

    def test_invalid_options(self):
        for args in [("--width", "0"), ("--width", "4097"), ("--width", "1+2"),
                     ("--width", "999999999999999999"), ("--color", "bad"),
                     ("--dialect", "bad"), ("--text", "a", "file"), ("--width",),
                     ("--unknown",), ("--text", "a", "--text", "b")]:
            p = shell('zmdown "$@"', *args)
            self.assertEqual(p.returncode, 2, (args, p.stderr))
            self.assertEqual(p.stdout, b"")

    def test_resource_limits(self):
        p = render(b"x" * (4 * 1024 * 1024 + 1))
        self.assertEqual(p.returncode, 1)
        self.assertIn(b"4 MiB", p.stderr)
        p = render("> " * 140 + "deep")
        self.assertEqual(p.returncode, 1)
        self.assertEqual(p.stdout, b"")

    def test_color_policy(self):
        self.assertNotIn(b"\x1b", render("**bold**").stdout)
        self.assertIn(b"\x1b", render("**bold**", "--color", "always").stdout)
        env = dict(ENV, NO_COLOR="1")
        p = shell('zmdown --color always --text "**bold**"', env=env)
        self.assertIn(b"\x1b", p.stdout)

    def test_shell_options_are_unchanged(self):
        p = shell('setopt shwordsplit ksharrays globsubst; '
                  'zmdown --plain --text "**one two**" || exit; '
                  '[[ -o shwordsplit && -o ksharrays && -o globsubst ]]')
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, b"one two\n")

    def test_pty_color_detection_width_and_no_color(self):
        for no_color in [False, True]:
            master, slave = pty.openpty()
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 16, 0, 0))
            env = dict(ENV)
            if no_color:
                env["NO_COLOR"] = "1"
            p = subprocess.Popen([SHELL, "-dfc", LOAD + 'zmdown --text "**one two three four five**"',
                                  "zmdown-pty", MODULES], stdin=slave, stdout=slave, stderr=slave, env=env)
            os.close(slave)
            chunks = []
            deadline = time.monotonic() + 10
            try:
                while time.monotonic() < deadline:
                    ready, _, _ = select.select([master], [], [], 0.2)
                    if not ready:
                        if p.poll() is not None:
                            break
                        continue
                    try:
                        data = os.read(master, 65536)
                    except OSError as exc:
                        if exc.errno == errno.EIO:
                            break
                        raise
                    if not data:
                        break
                    chunks.append(data)
                p.wait(timeout=2)
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
                os.close(master)
            output = b"".join(chunks)
            self.assertEqual(p.returncode, 0, output)
            self.assertEqual(b"\x1b" in output, not no_color)
            plain = SGR.sub(b"", output).replace(b"\r\n", b"\n")
            self.assertEqual(plain, b"one two three\nfour five\n")


if __name__ == "__main__":
    unittest.main(verbosity=2)
