# Building Android on GitHub's runners

A hosted runner has 4 CPU cores, 16 GB of memory, 6 hours and about 120 GB of
disk: too little for all of Android. These workflows split the build between
many of them. **Actions, Build Android, Run workflow** runs all of it; every
input can be left empty.

| Workflow | Runners | What it does |
| --- | --- | --- |
| Android 1: Set up | 1 | Pins every AOSP project, this tree and the kernel to a commit, makes the host container, and splits the download |
| Android 2: Download the sources | 6 | Each downloads a part of AOSP, toolchains included, and packs it |
| Android 3: Analyze and plan | 1 | Soong and Kati write the ninja files for all of the build, in about 2.5 hours; then a second job splits it with `plan_build.py` |
| Android 4: Compile | up to 12 | One wave of the plan (`base`, then `compile`, then `link`), a shard on each runner |
| Android 5: Package | 1 | Puts the results together, builds what is left, and makes the images |

The result is the artifact `gts6lwifi-images-<build>.tar.zst`: `boot.img` (with
Samsung's trailer), `dtbo.img` and `super_system.img`, to install as the main
[README](../../README.md#installing) says, and what they were built from.

## Going on after an error

Each result is an artifact named after a hash of what it was made from, and is
kept for a week. A job first looks for its own result, from any run, and does
nothing if it is there. So any of these goes on where the build stopped:

* **Re-run failed jobs**, in the run that failed.
* **Build Android** again, with the same inputs.
* **Only the workflow that failed**, from the Actions page. It takes the newest
  build, or the one named in `setup` (`setup-<build>.tar`, in the first
  workflow's summary). *Android 4* can also build a single shard.

A shard that fails keeps what it did build, and goes on from there. One that
runs out of time counts as done: whoever needs the rest builds it.

A change to `.github` alone doesn't start a build from scratch, one to the
device tree does (with the compiler cache). When a change to the scripts makes
their old results wrong, raise `FORMAT` in [`ci.sh`](ci.sh).

## How it stays the same on every runner

* **Host**: all steps run in one container ([`Dockerfile`](Dockerfile)), made
  once, from Ubuntu's archive as it was on a fixed day. The build itself has no
  network.
* **Sources and toolchains**: file system images, mounted read-only at the same
  path everywhere, with one time for all files.
* **Results**: what a runner adds to `out` is one more image. They are mounted on
  top of each other, and [`ninja_state.py`](ninja_state.py) merges ninja's
  records, so that ninja sees one build that was done in one place. If a runner
  left something out, ninja builds it later.

Nothing here knows AOSP's modules. The projects and their sizes come from the
manifest and its host, the steps from ninja's own graph, and the time that each
takes from the last build that finished. For another release, give its tag as
`aosp`; `Dockerfile` has the host's versions.

## Samsung's firmware

It can't be in a public repository, and artifacts of a public repository are
public. Without it the images start, but have no Wi-Fi, Bluetooth, modem,
sensors or speaker protection. To have it built in:

1. Put what `extract-files.sh` writes to `vendor/samsung/gts6lwifi` into a
   **private** repository, at its top.
2. Here, in Settings, Secrets and variables, Actions, set the variable
   `FIRMWARE_REPOSITORY` (`<owner>/<name>`), and the secrets `FIRMWARE_TOKEN` (a
   fine-grained token that can only read that repository's contents) and
   `IMAGE_PASSPHRASE` (any long one).

The firmware is then only on the runners that analyze and package. What is made
of it is left to the packaging, whose images are encrypted:

```bash
gpg --decrypt gts6lwifi-images-*.tar.zst.gpg | tar --zstd -x
```

The variable `ADB_KEYS` (the text of `adbkey.pub`, one per line) has the build
trust those computers, as `gts6lwifi-local/adb_keys` does in a local build.
