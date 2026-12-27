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
"""Pins a repo manifest to commits, and splits its projects into parts.

The parts are downloaded by a runner each, so they are balanced by the size
of the projects' files, which gitiles knows. A part's key is a hash of what is
in it: a part whose projects haven't changed is found again by its key.
"""

import argparse
import concurrent.futures
import hashlib
import json
import pathlib
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

# For a project whose host can't tell its size
DEFAULT_SIZE = 50 << 20

# Asking more than a thousand projects for their sizes takes some minutes, and
# much longer if the host finds that it is too often. What isn't known by then
# (in seconds) is asked for in the next build.
SIZES_TIME = 600


def run(*args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, text=True).stdout


def is_commit(revision):
    return len(revision) == 40 and all(c in "0123456789abcdef" for c in revision)


def remote_urls(root, manifest_url):
    """Each remote's URL, "" being the default one's."""
    urls = {}
    for remote in root.findall("remote"):
        # Relative URLs are relative to the manifest's own repository
        fetch = urllib.parse.urljoin(manifest_url, remote.get("fetch"))
        urls[remote.get("name")] = fetch.rstrip("/")
    urls[""] = urls[root.find("default").get("remote")]
    return urls


def superproject_commits(root, urls, workdir):
    """The commit of each path in the manifest's superproject, if it has one."""
    superproject = root.find("superproject")
    if superproject is None:
        return {}
    url = f"{urls[superproject.get('remote', '')]}/{superproject.get('name')}"
    revision = superproject.get("revision") or root.find("default").get("revision")
    git = ("git", "-C", str(workdir))
    run("git", "init", "-q", "--bare", str(workdir))
    run(*git, "fetch", "-q", "--depth=1", "--filter=blob:none", url, revision)
    commits = {}
    for line in run(*git, "ls-tree", "-r", "FETCH_HEAD").splitlines():
        meta, path = line.split("\t", 1)
        _, kind, commit = meta.split()
        if kind == "commit":
            commits[path] = commit
    return commits


def resolve(url, revision):
    """The commit a branch or a tag is at."""
    names = [revision] if revision.startswith("refs/") else [
        f"refs/heads/{revision}", f"refs/tags/{revision}"]
    refs = dict(reversed(line.split("\t")) for line in
                run("git", "ls-remote", url, *names, *(f"{n}^{{}}" for n in names)).splitlines())
    for name in names:
        for ref in (f"{name}^{{}}", name):
            if ref in refs:
                return refs[ref]
    raise SystemExit(f"{url} has no {revision}")


def project_size(url, commit, deadline):
    """The size of a project's files, or None if its host can't tell in time."""
    if not url.split("://", 1)[1].split("/", 1)[0].endswith(".googlesource.com"):
        return None
    query = f"{url}/+/{commit}/?format=JSON&recursive=1&long=1"
    delay = 5
    while time.monotonic() < deadline:
        try:
            with urllib.request.urlopen(query, timeout=60) as response:
                # The first line keeps browsers from running the answer
                entries = json.loads(response.read().split(b"\n", 1)[1])["entries"]
                return sum(entry.get("size", 0) for entry in entries)
        except urllib.error.HTTPError as error:
            if error.code == 404:
                return None
        except (OSError, ValueError):
            pass
        time.sleep(delay)
        delay = min(2 * delay, 60)
    return None


def split(projects, count):
    """Balances projects into parts: the largest first, each to the smallest part."""
    parts = [{"size": 0, "projects": []} for _ in range(count)]
    for project in sorted(projects, key=lambda p: (-p["size"], p["path"])):
        part = min(parts, key=lambda p: p["size"])
        part["size"] += project["size"]
        part["projects"].append(project)
    return [part for part in parts if part["projects"]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, help="the merged manifest (repo manifest)")
    parser.add_argument("--manifest-url", required=True)
    parser.add_argument("--paths", required=True, help="the projects to download, one per line")
    parser.add_argument("--revision", action="append", default=[], metavar="PATH=COMMIT",
                        help="use this commit of a project, and give it a part of its own")
    parser.add_argument("--sizes", required=True, help="known sizes by commit, updated")
    parser.add_argument("--parts", type=int, required=True)
    parser.add_argument("--salt", default="", help="what else the parts' contents depend on")
    parser.add_argument("--workdir", required=True, help="a git repository to make, for the superproject")
    parser.add_argument("--out", required=True, help="directory for the results")
    args = parser.parse_args()

    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    tree = ET.parse(args.manifest)
    root = tree.getroot()
    urls = remote_urls(root, args.manifest_url)
    commits = superproject_commits(root, urls, args.workdir)
    commits.update(item.split("=", 1) for item in args.revision)
    wanted = set(pathlib.Path(args.paths).read_text().split())
    default_revision = root.find("default").get("revision")

    projects = []
    for element in root.findall("project"):
        path = element.get("path") or element.get("name")
        if path not in wanted:
            root.remove(element)
            continue
        projects.append({"path": path, "element": element,
                         "url": f"{urls[element.get('remote', '')]}/{element.get('name')}"})
    if missing := wanted - {p["path"] for p in projects}:
        raise SystemExit(f"Not in the manifest: {' '.join(sorted(missing))}")
    if unused := {i.split("=", 1)[0] for i in args.revision} - wanted:
        raise SystemExit(f"--revision of no project: {' '.join(sorted(unused))}")

    sizes_file = pathlib.Path(args.sizes)
    sizes = json.loads(sizes_file.read_text()) if sizes_file.exists() else {}

    # The large ones first: toolchains and other prebuilts
    projects.sort(key=lambda p: (not p["path"].startswith("prebuilts/"), p["path"]))
    deadline = time.monotonic() + SIZES_TIME

    def pin(project):
        revision = project["element"].get("revision") or default_revision
        commit = commits.get(project["path"]) or (
            revision if is_commit(revision) else resolve(project["url"], revision))
        known = f"{project['url']}@{commit}"
        size = sizes[known] if known in sizes else project_size(
            project["url"], commit, deadline)
        return commit, revision, known, size

    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        for project, (commit, revision, known, size) in zip(projects, pool.map(pin, projects)):
            element = project.pop("element")
            element.set("revision", commit)
            if not is_commit(revision):
                element.set("upstream", revision)
            project["identity"] = ET.tostring(element, encoding="unicode").strip()
            project["commit"] = commit
            project["size"] = DEFAULT_SIZE if size is None else size
            if size is not None:
                sizes[known] = size
            else:
                print(f"{project['path']}: size unknown", file=sys.stderr)

    # The commits say it all: nothing may move under them
    if (superproject := root.find("superproject")) is not None:
        root.remove(superproject)
    tree.write(out / "pinned.xml", encoding="UTF-8", xml_declaration=True)
    used = {f"{p['url']}@{p['commit']}" for p in projects}
    sizes_file.write_text(json.dumps({k: v for k, v in sorted(sizes.items()) if k in used}))

    # What changes from one build to the next doesn't make the rest new
    given = {item.split("=", 1)[0] for item in args.revision}
    groups = split([p for p in projects if p["path"] not in given], args.parts)
    groups += [{"size": p["size"], "projects": [p]} for p in projects if p["path"] in given]

    parts = []
    for index, part in enumerate(groups, 1):
        members = sorted(part["projects"], key=lambda p: p["path"])
        digest = hashlib.sha256(args.salt.encode())
        for project in members:
            digest.update(f"\n{project['identity']}".encode())
        parts.append({"index": index, "key": digest.hexdigest()[:16], "size": part["size"]})
        (out / f"part-{index}.txt").write_text("".join(f"{p['path']}\n" for p in members))
        print(f"part {index}: {part['size'] / 1e9:.1f} GB, {len(members)} projects")
    (out / "parts.json").write_text(json.dumps(parts, indent=1))


if __name__ == "__main__":
    main()
