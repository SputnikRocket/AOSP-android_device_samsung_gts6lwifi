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
"""Splits a ninja build between runners.

Reads what the goals need as ninja itself sees it (ninja -t graph, on standard
input), so nothing here depends on how Soong or Kati write their files. The
steps are then divided into waves, one after the other, each with one or more
shards that run at the same time:

  base     what many modules need: host tools, common headers, API stubs
  compile  most of the rest, in as many shards as there are runners
  link     what needs the results of several compile shards, and isn't needed
           by another step like that

Everything else, the images above all, is left to the packaging. A shard only
has steps whose inputs are in earlier waves or in itself, so no two runners do
the same work. If the plan is wrong about a step, ninja still builds it where
it is needed: a bad plan costs time, never a wrong build.

A step's cost is the time it took in the last build that has it, or else a
guess by its rule.
"""

import argparse
import json
import pathlib
import re
import sys

# Seconds, by the rule's name, for steps no build has timed yet
RULE_COSTS = (
    (re.compile(r"metalava|droidstubs"), 150),
    (re.compile(r"r8|proguard"), 60),
    (re.compile(r"rustc|rustdoc|clippy"), 12),
    (re.compile(r"kotlin|kapt|ksp"), 40),
    (re.compile(r"javac|errorprone|d8"), 20),
    (re.compile(r"turbine|dexpreopt|dex2oat"), 8),
    (re.compile(r"header-abi|sAbi|clang-?tidy", re.I), 4),
    (re.compile(r"^g\.cc\.(cc|sharedLibrary|ld)|cxx"), 4),
)
DEFAULT_COST = 0.3

# Consumers in this many modules are as good as any number
MANY = 640
BASE_THRESHOLDS = (10, 20, 40, 80, 160, 320, MANY)

NODE = re.compile(r'^"(0x[0-9a-f]+)" \[label="(.*)"(, shape=ellipse)?\]$')
LINK = re.compile(r'^"(0x[0-9a-f]+)" -> "(0x[0-9a-f]+)"(?: \[label=" (.*)"\])?')
VARIANT = re.compile(r"/(android|linux|darwin|windows|common|host)_[^/]*(/|$).*")


class Graph:
    """The steps, numbered so that each comes after the ones it needs."""

    def __init__(self, lines):
        files = {}      # ninja's name of a file -> its path
        rules = []      # by step
        inputs = []     # by step, files
        outputs = []    # by step, files
        steps = {}      # ninja's name of a step -> its number

        def add_step(rule):
            rules.append(rule)
            inputs.append([])
            outputs.append([])
            return len(rules) - 1

        for line in lines:
            if match := LINK.match(line):
                source, target, rule = match.groups()
                if rule is not None:
                    # A step with one input and one output is just the arrow
                    step = add_step(rule)
                    inputs[step].append(source)
                    outputs[step].append(target)
                elif source in steps:
                    outputs[steps[source]].append(target)
                else:
                    inputs[steps[target]].append(source)
            elif match := NODE.match(line):
                name, label, is_step = match.groups()
                if is_step:
                    steps[name] = add_step(label)
                else:
                    files[name] = label

        maker = {file: step for step, made in enumerate(outputs) for file in made}
        order = self._order(inputs, maker)
        number = {step: i for i, step in enumerate(order)}
        self.rules = [rules[s] for s in order]
        # ninja gives no name for an output that nothing needs. Each step has at
        # least one that is needed, or it wouldn't be here.
        self.outputs = [[files[f] for f in outputs[s] if f in files] for s in order]
        self.needs = [sorted({number[maker[f]] for f in inputs[s] if f in maker}) for s in order]
        self.sources = [[files[f] for f in inputs[s] if f not in maker] for s in order]

    @staticmethod
    def _order(inputs, maker):
        """Depth first, so that what is needed together is close together."""
        needed = {maker[f] for made in inputs for f in made if f in maker}
        order = []
        seen = bytearray(len(inputs))
        for root in range(len(inputs)):
            if root in needed or seen[root]:
                continue
            seen[root] = 1
            stack = [(root, iter(inputs[root]))]
            while stack:
                step, rest = stack[-1]
                for file in rest:
                    below = maker.get(file)
                    if below is not None and not seen[below]:
                        seen[below] = 1
                        stack.append((below, iter(inputs[below])))
                        break
                else:
                    stack.pop()
                    order.append(step)
        return order

    def __len__(self):
        return len(self.rules)

    def module(self, step):
        """The module a step belongs to, near enough: its output's directory."""
        return VARIANT.sub("", self.outputs[step][0].rsplit("/", 1)[0])


def step_costs(graph, timings):
    costs = []
    for rule, outputs in zip(graph.rules, graph.outputs):
        if rule == "phony":
            costs.append(0)
            continue
        cost = next((timings[o] for o in outputs if o in timings), None)
        if cost is None:
            cost = next((c for pattern, c in RULE_COSTS if pattern.search(rule)), DEFAULT_COST)
        costs.append(cost)
    return costs


def private_steps(graph, prefixes):
    """The steps that read private files, or what was made of them."""
    private = bytearray(len(graph))
    if prefixes:
        for step in range(len(graph)):
            private[step] = any(private[n] for n in graph.needs[step]) or any(
                path.startswith(prefixes) for path in graph.sources[step])
    return private


def base_steps(graph, costs, private, budget):
    """What many modules need, with all that it needs itself, within a budget."""
    users = [set() for _ in range(len(graph))]
    for step in reversed(range(len(graph))):
        # A phony step only passes on who needs it
        mine = users[step] if graph.rules[step] == "phony" else {graph.module(step)}
        for need in graph.needs[step]:
            if len(users[need]) < MANY:
                users[need] |= mine
    count = [len(u) for u in users]
    for threshold in BASE_THRESHOLDS:
        chosen = bytearray(len(graph))
        for step in reversed(range(len(graph))):
            if not chosen[step] and (count[step] < threshold or graph.rules[step] == "phony"):
                continue
            if private[step]:
                chosen[step] = 0
                continue
            chosen[step] = 1
            for need in graph.needs[step]:
                chosen[need] = 1
        if sum(c for c, use in zip(costs, chosen) if use) <= budget:
            break
    return chosen


def partition(graph, costs, todo, done, count):
    """Shards for the steps to do that need no more than what is done.

    A step goes to the shard that has what it needs. One that needs nothing of
    this wave goes to the shard being filled, one that needs several shards has
    to wait for the next wave. Returns a shard, or None, for each step.
    """
    limit = sum(c for c, use in zip(costs, todo) if use) / count
    best = None
    for _ in range(4):
        place = [None] * len(graph)
        reach = [0] * len(graph)    # the shards a step needs, as bits
        load = [0.0] * count
        current = 0
        for step in range(len(graph)):
            if done[step]:
                continue
            bits = 0
            for need in graph.needs[step]:
                bits |= reach[need]
            if graph.rules[step] == "phony":
                reach[step] = bits
                continue
            if todo[step] and not bits:
                while load[current] >= limit and current < count - 1:
                    current += 1
                shard = current
            elif todo[step] and bits > 0 and not bits & (bits - 1):
                shard = bits.bit_length() - 1
            else:
                shard = None
            if shard is None:
                reach[step] = -1    # in no shard: whatever needs it waits, too
            else:
                place[step] = shard
                reach[step] = 1 << shard
                load[shard] += costs[step]
        if best is None or max(load) < best[0] and sum(load) >= 0.95 * best[1]:
            best = (max(load), sum(load), place)
        # What has to wait makes room: fill the shards less
        limit = (limit + sum(load) / count) / 2
    return best[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shards", type=int, required=True, help="of the compile wave")
    parser.add_argument("--timings", help="seconds by output, of an earlier build")
    parser.add_argument("--private", action="append", default=[], metavar="PATH",
                        help="leave all that is made of these files to the packaging")
    parser.add_argument("--include", required=True, help="the build's own ninja file")
    parser.add_argument("--ninja-file", required=True, help="to write: a target for each shard")
    parser.add_argument("--plan", required=True, help="to write: the waves, as JSON")
    args = parser.parse_args()

    timings = {}
    if args.timings and pathlib.Path(args.timings).exists():
        timings = json.loads(pathlib.Path(args.timings).read_text())
    graph = Graph(sys.stdin)
    if not len(graph):
        raise SystemExit("Nothing to build: no graph on standard input")
    costs = step_costs(graph, timings)
    private = private_steps(graph, tuple(args.private))
    total = sum(costs)
    known = sum(1 for o in graph.outputs if any(f in timings for f in o))
    print(f"{len(graph)} steps, {total / 3600:.1f} hours, {known} timed before, "
          f"{sum(private)} private")

    done = bytearray(len(graph))
    waves = []

    def add_wave(name, todo, count):
        place = partition(graph, costs, todo, done, count)
        shards = []
        for shard in range(count):
            steps = [s for s, p in enumerate(place) if p == shard]
            if steps:
                shards.append({"name": f"{name}-{len(shards) + 1}", "steps": len(steps),
                               "cost": round(sum(costs[s] for s in steps)),
                               "targets": [graph.outputs[s][0] for s in steps]})
                for step in steps:
                    done[step] = 1
        # A phony step is done when all that it needs is
        for step in range(len(graph)):
            if graph.rules[step] == "phony" and all(done[n] for n in graph.needs[step]):
                done[step] = 1
        waves.append({"name": name, "shards": shards})
        for shard in shards:
            print(f"{shard['name']}: {shard['steps']} steps, {shard['cost'] / 3600:.2f} hours")

    def rest():
        return bytearray(not d and not p for d, p in zip(done, private))

    def cost_of(steps):
        return sum(c for c, use in zip(costs, steps) if use)

    # As much as a compile shard has, so that the waves take about as long
    add_wave("base", base_steps(graph, costs, private, total / (args.shards + 1)), 1)
    add_wave("compile", rest(), args.shards)
    left = cost_of(rest())
    add_wave("link", rest(), max(1, min(args.shards, round(left / total * args.shards * 2))))
    left = sum(c for c, d in zip(costs, done) if not d)
    print(f"packaging: {done.count(0)} steps, {left / 3600:.2f} hours")

    with open(args.ninja_file, "w", encoding="utf-8") as ninja:
        # Android's ninja only lets a step that makes no file need others like it
        ninja.write(f"include {args.include}\n"
                    "rule ci-shard\n  command = true\n  phony_output = true\n")
        for wave in waves:
            for shard in wave["shards"]:
                targets = shard.pop("targets")
                ninja.write(f"build ci-{shard['name']}: ci-shard")
                for target in targets:
                    escaped = target.replace("$", "$$").replace(" ", "$ ").replace(":", "$:")
                    ninja.write(f" $\n  {escaped}")
                ninja.write("\n")
    pathlib.Path(args.plan).write_text(json.dumps(
        {"steps": len(graph), "cost": round(total), "packaging": round(left), "waves": waves},
        indent=1))


if __name__ == "__main__":
    main()
