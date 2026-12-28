#!/usr/bin/env python3
#
# Copyright (C) 2026 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Leaves out of a ninja build what some targets don't need.

Android's ninja files have some 3.5 million steps, of which an image needs one
in twenty. Loading all of them takes ninja 15 GB of memory, on every runner.

Writes copies of the files with only the steps that the targets need, and the
rules and variables that those use, and prints the validations: what ninja runs
together with a step although nothing needs its result. A step's command stays
the same to the letter, which is how ninja knows what is up to date.

The copies don't tell ninja to run the validations. It would run them on the
runner that has the step, with all that they need. The target ci-all has them,
and the targets that were given.
"""

import argparse
import mmap
import pathlib
import re

# A line goes on after "$" at its end. Everything below a statement that belongs
# to it is indented. Possessive, because some statements have megabytes.
LINE = rb"[^$\n]*+(?:\$.[^$\n]*+)*+(?:\n|\Z)"
BODY = rb"(?:[ \t]" + LINE + rb")*+"
BUILD = re.compile(rb"^build ([^:$]*+(?:\$.[^:$]*+)*+):", re.M | re.S)
FIRST_LINE = re.compile(LINE, re.S)
REST = re.compile(LINE + BODY, re.S)
OTHER = re.compile(
    rb"^(?:(rule|pool|subninja|include|default) +([^\n]*)|([\w.-]+) *=)", re.M)
TOKEN = re.compile(rb"\|\||\|@|\||(?:[^\s$|]++|\$[^\n])++")
REFERENCE = re.compile(rb"\$(?:\$|\{([\w.-]+)\}|([\w-]+))")
CHECKS = re.compile(rb"(?:\s|\$\n)+\|@")
ESCAPE = re.compile(rb"\$(?:\{([\w.-]+)\}|([\w-]+)|\n[ \t]*|(.))", re.S)


class Ninja:
    def __init__(self, top):
        self.files = {}         # path -> its text
        self.makers = {}        # output -> (path, where its statement starts)
        self.rules = {}         # name -> [(path, start, end)]
        self.variables = {}     # the same
        self.others = {}        # path -> [(start, end, new text or None)], always kept
        self.names = {}         # path -> the copy's name
        self._load(top)

    def _load(self, path):
        self.names[path] = f"{len(self.names)}.ninja"
        with open(path, "rb") as file:
            text = mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ)
        self.files[path] = text
        others = self.others[path] = []
        for match in OTHER.finditer(text):
            kind, name, variable = match.groups()
            start, end = match.start(), REST.match(text, match.start()).end()
            if variable == b"builddir" or kind == b"pool":
                others.append((start, end, None))
            elif variable:
                self.variables.setdefault(variable, []).append((path, start, end))
            elif kind == b"rule":
                self.rules.setdefault(name.strip(), []).append((path, start, end))
            elif kind in (b"subninja", b"include"):
                child = self.expand(name.strip()).decode()
                self._load(child)
                others.append((start, end, (kind, child)))
        for match in BUILD.finditer(text):
            for output in self.paths(match[1]):
                self.makers[output] = (path, match.start())

    def expand(self, text):
        """The value of a text with ninja's escapes and the files' variables."""
        def value(match):
            name = match[1] or match[2]
            if not name:
                return match[3] or b""
            found = self.variables.get(name)
            if not found:
                return b""
            path, start, end = found[-1]
            return self.expand(self.files[path][start:end].split(b"=", 1)[1].strip())
        return ESCAPE.sub(value, text) if b"$" in text else text

    def paths(self, text):
        return [self.expand(t) for t in TOKEN.findall(text) if t[:1] != b"|"]

    def needed(self, targets):
        """The statements that make the targets, and the validations."""
        steps = set()
        validations = []
        todo = list(targets)
        while todo:
            step = self.makers.get(todo.pop())
            if step is None or step in steps:
                continue
            path, start = step
            text = self.files[path]
            head = BUILD.match(text, start).end()
            tokens = TOKEN.findall(text[head:FIRST_LINE.match(text, head).end()])
            steps.add(step)
            if b"|@" in tokens:
                at = tokens.index(b"|@")
                checks = [self.expand(t) for t in tokens[at + 1:]]
                validations += checks
                todo += checks
                tokens = tokens[:at]
            todo += [self.expand(t) for t in tokens[1:] if t[:1] != b"|"]
        return steps, list(dict.fromkeys(validations))

    def write(self, steps, directory):
        """Copies of the files with these steps, and what they use."""
        keep = {path: {start: (end, new) for start, end, new in others}
                for path, others in self.others.items()}
        names = set()

        def use(text, todo):
            for match in REFERENCE.finditer(text):
                name = match[1] or match[2]
                if name and name not in names:
                    names.add(name)
                    todo.append(name)

        todo = []
        rules = set()
        for path, start in steps:
            text = self.files[path]
            head = BUILD.match(text, start).end()
            end = REST.match(text, head).end()
            first = FIRST_LINE.match(text, head).end()
            checks = CHECKS.search(text, head, first)
            statement = text[start:checks.start()] + b"\n" + text[first:end] if checks else text[start:end]
            keep[path][start] = (end, statement)
            use(statement, todo)
            rules.add(TOKEN.search(text, head)[0])
        for rule in rules:
            for path, start, end in self.rules.get(rule, ()):
                keep[path][start] = (end, None)
                use(self.files[path][start:end], todo)
        while todo:
            for path, start, end in self.variables.get(todo.pop(), ()):
                keep[path][start] = (end, None)
                use(self.files[path][start:end], todo)

        for path, statements in keep.items():
            text = self.files[path]
            with open(directory / self.names[path], "wb") as file:
                for start, (end, new) in sorted(statements.items()):
                    if isinstance(new, bytes):
                        file.write(new)
                    elif new:
                        kind, child = new
                        file.write(b"%s %s\n" % (kind, str(directory / self.names[child]).encode()))
                    else:
                        file.write(text[start:end])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=pathlib.Path, required=True,
                        help="the directory for the copies; the first one is 0.ninja")
    parser.add_argument("ninja_file")
    parser.add_argument("targets", nargs="+")
    args = parser.parse_args()

    ninja = Ninja(args.ninja_file)
    targets = [t.encode() for t in args.targets]
    for target in targets:
        if target not in ninja.makers:
            raise SystemExit(f"Nothing makes {target.decode()}")
    steps, validations = ninja.needed(targets)
    args.out.mkdir(parents=True, exist_ok=True)
    ninja.write(steps, args.out)
    with open(args.out / "0.ninja", "ab") as file:
        file.write(b"build ci-all: phony")
        for target in dict.fromkeys(targets + validations):
            file.write(b" $\n  " + re.sub(rb"[$ :]", rb"$\g<0>", target))
        file.write(b"\n")
    print(f"{len(steps)} steps needed for {' '.join(args.targets)}, "
          f"{len(validations)} validations, of {len(ninja.makers)} files that could be made")


if __name__ == "__main__":
    main()
