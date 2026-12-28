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
shards that run at the same time. A shard only has steps whose inputs are in
earlier waves or in itself, so no two runners do the same work.

There are two kinds of waves. One shard alone makes what many modules need, such
as host tools and common headers. Several shards make all that doesn't need more
than one of them. Of the waves that could come next, the one that gets most done
in its time does, until another wave takes longer than it saves. Everything
left, the images above all, is for the packaging.

If the plan is wrong about a step, ninja still builds it where it is needed: a
bad plan costs time, never a wrong build.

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
COMMON_THRESHOLDS = (10, 20, 40, 80, 160, 320, MANY)

# The workflow has jobs for as many
MAX_WAVES = 6
# Seconds until a runner has its container and all layers, and to keep its results
OVERHEAD = 600
# Steps that a runner has going at a time
PARALLEL = 5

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


class Planner:
    def __init__(self, graph, costs, private, shards):
        self.graph = graph
        self.costs = costs
        self.private = private
        self.shards = shards
        self.done = bytearray(len(graph))

    def left(self):
        return sum(c for c, d in zip(self.costs, self.done) if not d)

    def common(self, budget):
        """A shard with what many modules need, and all that it needs itself."""
        graph = self.graph
        users = [set() for _ in range(len(graph))]
        for step in reversed(range(len(graph))):
            if self.done[step]:
                continue
            # A phony step only passes on who needs it
            mine = users[step] if graph.rules[step] == "phony" else {graph.module(step)}
            for need in graph.needs[step]:
                if len(users[need]) < MANY:
                    users[need] |= mine
        count = [len(u) for u in users]
        for threshold in COMMON_THRESHOLDS:
            chosen = bytearray(len(graph))
            for step in reversed(range(len(graph))):
                if self.done[step] or self.private[step]:
                    chosen[step] = 0
                    continue
                if not chosen[step] and (count[step] < threshold or graph.rules[step] == "phony"):
                    continue
                chosen[step] = 1
                for need in graph.needs[step]:
                    chosen[need] = 1
            if sum(c for c, use in zip(self.costs, chosen) if use) <= budget:
                return [[s for s, use in enumerate(chosen) if use and graph.rules[s] != "phony"]]
        return []

    def parallel(self, limit):
        """Shards of steps that hang together, in groups that cost up to a limit.

        A step joins all groups that it needs into one. If that one would cost
        too much, the step has to wait for the next wave.
        """
        graph, costs, done = self.graph, self.costs, self.done
        group = list(range(len(graph)))
        total = [0.0] * len(graph)
        # The groups that a step needs, by any of their steps; None: it waits
        reach = [()] * len(graph)

        def find(step):
            while group[step] != step:
                group[step] = group[group[step]]
                step = group[step]
            return step

        for step in range(len(graph)):
            if done[step]:
                continue
            groups = set()
            for need in graph.needs[step]:
                if reach[need] is None:
                    groups = None
                    break
                groups.update(map(find, reach[need]))
            cost = costs[step]
            if groups is not None and len(groups) > 1:
                if sum(total[g] for g in groups) + cost > limit:
                    groups = None
            if groups is None or self.private[step]:
                reach[step] = None
            elif graph.rules[step] == "phony":
                reach[step] = tuple(groups)
            else:
                into = max(groups, key=total.__getitem__, default=step)
                if groups and total[into] + cost > limit:
                    reach[step] = None
                    continue
                for other in groups:
                    if other != into:
                        group[other] = into
                        total[into] += total[other]
                group[step] = into
                total[into] += cost
                reach[step] = (into,)

        members = {}
        for step in range(len(graph)):
            if not done[step] and reach[step] is not None and graph.rules[step] != "phony":
                members.setdefault(find(step), []).append(step)
        shards = [[] for _ in range(self.shards)]
        load = [0.0] * self.shards
        for root in sorted(members, key=lambda r: -total[r]):
            shard = load.index(min(load))
            shards[shard] += members[root]
            load[shard] += total[root]
        return [sorted(s) for s in shards if s]

    def seconds(self, steps):
        """How long a runner takes: at least its longest chain of steps."""
        end = {}
        for step in steps:
            end[step] = self.costs[step] + max(
                (end.get(n, 0) for n in self.graph.needs[step]), default=0)
        return max(max(end.values(), default=0), sum(self.costs[s] for s in steps) / PARALLEL)

    def next_wave(self):
        """The shards that get most done in their time, and that time."""
        left = self.left()
        waves = [self.common(left * part) for part in (0.02, 0.05, 0.1)]
        waves += [self.parallel(left / self.shards * part) for part in (0.1, 0.3, 0.6, 1)]
        best = None
        for shards in waves:
            if shards:
                time = OVERHEAD + max(self.seconds(s) for s in shards)
                rate = sum(self.costs[s] for shard in shards for s in shard) / time
                if best is None or rate > best[0]:
                    best = (rate, time, shards)
        return best and best[1:]

    def finish(self, shards):
        for shard in shards:
            for step in shard:
                self.done[step] = 1
        # A phony step is done when all that it needs is
        for step in range(len(self.graph)):
            if self.graph.rules[step] == "phony":
                self.done[step] = all(self.done[n] for n in self.graph.needs[step])

    def rest(self):
        return [s for s in range(len(self.graph)) if not self.done[s]]

    def waves(self):
        """The waves, and the seconds that all of the build takes."""
        waves = []
        time = 0
        best = (OVERHEAD + self.seconds(self.rest()), 0)
        while len(waves) < MAX_WAVES and (wave := self.next_wave()):
            waves.append(wave[1])
            time += wave[0]
            self.finish(wave[1])
            best = min(best, (time + OVERHEAD + self.seconds(self.rest()), len(waves)))
        waves = waves[:best[1]]
        self.done = bytearray(len(self.graph))
        for shards in waves:
            self.finish(shards)
        return waves, best[0]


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

    planner = Planner(graph, costs, private, args.shards)
    waves, time = planner.waves()
    plan = []
    targets = {}
    for number, shards in enumerate(waves, 1):
        plan.append({"name": f"wave{number}", "shards": []})
        for i, steps in enumerate(shards, 1):
            name = f"wave{number}-{i}"
            targets[name] = [graph.outputs[s][0] for s in steps]
            plan[-1]["shards"].append({"name": name, "steps": len(steps),
                                       "cost": round(sum(costs[s] for s in steps))})
            print(f"{name}: {len(steps)} steps, {sum(costs[s] for s in steps) / 3600:.2f} hours, "
                  f"in {planner.seconds(steps) / 3600:.2f}")
    rest = planner.rest()
    left = planner.left()
    print(f"packaging: {len(rest)} steps, {left / 3600:.2f} hours, "
          f"in {planner.seconds(rest) / 3600:.2f}")
    print(f"All of it should take {time / 3600:.1f} hours, "
          f"and no less than {planner.seconds(range(len(graph))) / 3600:.1f} on one runner")

    with open(args.ninja_file, "w", encoding="utf-8") as ninja:
        # Android's ninja only lets a step that makes no file need others like it
        ninja.write(f"include {args.include}\n"
                    "rule ci-shard\n  command = true\n  phony_output = true\n")
        for name, files in targets.items():
            ninja.write(f"build ci-{name}: ci-shard")
            for file in files:
                escaped = file.replace("$", "$$").replace(" ", "$ ").replace(":", "$:")
                ninja.write(f" $\n  {escaped}")
            ninja.write("\n")
    pathlib.Path(args.plan).write_text(json.dumps(
        {"steps": len(graph), "cost": round(total), "packaging": round(left),
         "seconds": round(time), "waves": plan}, indent=1))


if __name__ == "__main__":
    main()
