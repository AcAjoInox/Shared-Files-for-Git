🇮🇹 [Leggi in italiano](README.it.md)
🇬🇧 [Read in English](README.md)

# Shared Files for Git

A **shared file** in several Git™ repositories, always aligned.

A common header, a configuration file, a script: they are often needed by more than one project, and copying them by hand sooner or later leaves you with different copies. `git shared` is a git extension that keeps **the same file aligned across several repositories**. You change the file in any of the projects and publish it; the other projects learn that a new version exists and adopt it when they want, with one command.

The file stays a regular file: anyone using the repository without the extension sees it, builds it and uses it as always.

> **Status:** first release, sharing between repositories on the **same machine** and through **remote repositories**: see [Remote repositories](#remote-repositories). Sovereigns, heirs and signatures are in **beta**.

## Installation

**Windows, without compiling.** Download [`dist/windows/git-shared.exe`](dist/windows/git-shared.exe) (built from the latest tag, v0.19.0) and put it in a folder of your `PATH`, for example `%USERPROFILE%\bin`. It needs only git 2.34 or later. Check with `git shared -h`; the manual is in `git shared help`. For `git shared maps` and `git shared live`, put [`git-shared-maps.exe`](dist/windows/git-shared-maps.exe) and [`git-shared-live.exe`](dist/windows/git-shared-live.exe) next to it. The files are not signed, so Windows may warn you the first time you run them.

**From the sources.** You need git 2.34 or later, `make` and `gcc` (MinGW-w64 on Windows).

```bash
make            # build
make install    # copy the executables to ~/bin (Windows: %USERPROFILE%\bin)
git shared -h   # check
make test       # run the test suite (on Windows, from Git Bash)
```

If `git shared` is not found, add the folder with the executable to your `PATH`. On Windows, to also get `git shared --help`, run `make install` as administrator.

The tests run several files at a time: by default half of the logical processors of the machine. Set `JOBS` to choose another number, for example `make test JOBS=4`, or `make test JOBS=1` to run them one at a time.

**Shorter names (optional).** If you use the separate programs often, give them an alias in your git configuration:

```bash
git config --global alias.mshared "shared maps"    # git mshared
git config --global alias.gshared "shared group"   # git gshared
git config --global alias.tshared "shared twin"    # git tshared
```

## Two-minute tour

```bash
# Project A: make the header shared
cd ~/projects/A
git shared set include/common.h
git commit -m "common.h becomes shared"

# Project B: link it (the path can be different)
cd ~/projects/B
git shared link ~/projects/A/include/common.h inc/common.h   # B gets a real copy of the file
git commit -m "link common.h"         # from now on A and B know each other

# In B, change the header and publish
git commit -am "add MAX_LEN"
git shared publish                    # A gets a notice

# In A, adopt the new version
cd ~/projects/A
git shared status                     # optional; common.h: new version to apply
git shared update                     # get the new version of the file
git commit -m "update common.h"       # confirm the new version of the file
```

```mermaid
sequenceDiagram
    participant A as Project A
    participant B as Project B
    Note over A: git shared set include/common.h<br/>git commit
    B->>A: git shared link
    A-->>B: history of common.h
    Note over B: git commit
    Note over A,B: A and B are peers
    Note over B: change common.h<br/>git commit
    B->>A: git shared publish (notice)
    Note over A: git shared status: new version to apply<br/>git shared update<br/>git commit
```

**Without changing folder.** The last step can be done from B:

```bash
# From B: update A without going there
git shared update ../A                    # every shared file of A
git shared update ../A include/common.h   # only common.h (path relative to A)
```

The first argument is a folder, so it is the repository to update: it is the same as `git -C ../A shared update`. Without `-c` the commit in A is still to do.

**Every repository at once.** With `--peers` you update this repository and every peer of its files, with a commit in each one:

```bash
# From B, after publish: A and every other peer get the new version
git shared update --peers
```

The peers work in parallel. In each one, only a new version on a file with no local changes is applied. The cases that need a look by hand are skipped, each with its reason: local changes, divergence, a merge or rebase in progress. A repository that does not want to be updated from outside opts out with `git config shared.peerUpdate false`.

## How it works

- **No main repository.** All the repositories that use the file (the *peers*) are equal, and all of them can change it. There is no server: the repositories talk to each other directly.
- **`.gitshared`.** Lists the shared files of the repository. It is managed by the extension and versioned with the repository, like `.gitmodules`.
- **One history per file.** Each shared file has its own small history of versions, the same in every peer and separate from the project's.
- **Publish, receive, apply.** `publish` creates a version and notifies the peers. Each peer finds out about the new version by itself, at its next `git shared` command, and the shared file is left as it is. `update` brings the new version into the project, and you confirm it with a commit. The decision is always yours.

## The `.gitshared` file

`.gitshared` sits at the root of the repository and is committed like any other file: every commit carries the list of its shared files and, for each one, the version its content comes from. The extension takes care of it for you. An example, with two shared files:

```ini
# Managed by 'git shared': do not edit by hand.
# This repository shares files with other repositories: run 'git shared status'.
[shared "common.h"]
	id = 3f2a9c4e7b1d4e0f8a6c2b5d9e1f7a3c
	birth = 9c41e0b5d2a7f3c8e6b1a4d0f9e2c7b5a3d8e1f6
	path = include/common.h
	branch = main
	base = 7d2e5b9a1c4f8e3d6b0a2c5f9e1d4b7a8c3e6f0d
[shared "config.json"]
	id = b81e47d02c9f4a6e93d5f0a1c7e2b648
	birth = 0000000000000000000000000000000000000000
	path = config/config.json
	oldpath = settings.json
	branch = main
	branch = release
	base = 0000000000000000000000000000000000000000
```

| Entry | What it says | Written by |
|---|---|---|
| `[shared "<name>"]` | The name of the shared file: the same in every peer, even where the path differs | `set`, `link` |
| `id` | The UUID of the shared file, the key of its history of versions | `set`; `link` copies it |
| `birth` | The birth: the version with which the file first entered a remote repository (the creator). With the UUID it forms the signed ID `<uuid><birth>` shown by `git shared status`. It is zero while the file is only local | the first `push` (with its own commit of `.gitshared`) |
| `path` | Where the file is in this repository | `set`, `link`, `mv` |
| `oldpath` | The paths it had before a `git shared mv`, one line each | `mv` |
| `branch` | The default branches where the file is shared, one line each. `set`, `link` and a cloned repository copy them into the local list, which `git shared branch` changes; on a branch that is not in it the file is a regular file (*suspended*) | `set`, `link`, `git shared branch --default` |
| `base` | The version the committed content comes from: what tells a new version to apply from a change of yours to publish. Zero means the first version; `none` means no common version yet (after `link --merge`) | `link`, and `update`, `pull`, `update --peers` together with the file |

What to know about the `.gitshared` file:

- **It travels with the commits.** Switching branch, resetting, merging or pulling a branch from a colleague brings the right `.gitshared` along, so the state of the file is always the one of the commit you are on. `publish` does not touch it: the new version records the commit it comes from (`From: <commit>`) instead.
- **Do not edit it by hand.** A `base` that is not a version of the file, or no `base` at all, makes the file *inconsistent*. `publish` refuses a `base` that entered with a commit that did not touch the file, because publishing on a base moved by hand would undo the versions of the peers. `verify --base` fails if `id` or `birth` change, or if `base` goes back.
- **On a merge conflict in `.gitshared`** (two branches that applied different versions of the same file), keep the newer `base` for each file, then `git add .gitshared`; `git shared status` says so.
- **What is only yours stays out.** The peers of the file, operations waiting for their commit and what was last seen on the remote are per-repository data: they live in `.git/config`, under `[shared "<id>"]`, and are never committed.

## The rules

1. **Only committed work counts.** An uncommitted change is never published. `set`, `link`, `unlink` and `mv` take effect at the commit: until then you can cancel them with `git restore`.
2. **You decide when.** Nothing is published except by `git shared publish`, and the commands never commit by themselves. With `-c` or `-m "message"` they commit right away, and so does `update --peers`, in every repository, but only the shared file and `.gitshared`: the rest of the staging area stays out of the commit.
3. **Your work is never lost.** `update` does not overwrite uncommitted changes, staged ones included. Forcing it takes `-f`.
4. **No change is thrown away.** If two repositories change the file independently, `update` merges the versions like `git merge`. On a conflict, resolve the markers, `git add` and run `git shared update` again, or keep one of the two versions, whole, with `git shared update --ours` or `--theirs`. A binary file is never merged: the file keeps your version and you choose with `--ours` or `--theirs`. To give up, use `git shared update --abort`.
5. **Nothing is locked.** You can change the file even if your copy is behind: the file is *diverged*, and `update` merges when you want it to.

## Commands

| Command | What it does |
|---|---|
| `git shared set <file>` | Makes a file of the repository shared |
| `git shared link <file-in-other-repo> [<dest>]` | Links a file shared by another repository; a copy that already exists is kept and `update` aligns it |
| `git shared link --to <version> <file> [<dest>]` | The same, at an older version instead of the latest |
| `git shared link <url> [<name> [<dest>]]` | Remote: links by name a file that `<url>` shares and is the authority of; without `<name>`, its only shared file. With the signed ID in place of the name, also from a copy |
| `git shared ls <url>` | Remote: lists the shared files of a remote repository, with name, signed ID, creator and authority; `--porcelain` for scripts |
| `git shared signers <file>` | Remote (beta): the keys that sign a file born with `push --sign`; `add`, `ratify` and `remove` change them |
| `git shared unlink <file>` | Stops sharing the file, which stays as a regular file |
| `git shared mv <file> <dest>` | Renames a shared file, only in this repository |
| `git shared status [--peers] [--remote] [--porcelain] [-z]` | State of each shared file; with `--peers`, also that of the peers; with `--remote`, first asks the creators; with `--porcelain`, a stable format for scripts; with `--no-receive`, changes nothing |
| `git shared log [-n <num>] [<file>]` | The versions of a shared file, the latest first, with the graph of merges, the declared author and the changes of authority; `--porcelain` for scripts |
| `git shared compare [<file>] [<version> [<version>]]` | How two versions of a shared file are related, without reading the history between them: which one contains the other, what each has more (repository by repository), how much history they share. Without versions, this branch against the latest version; `--porcelain` for scripts |
| `git shared publish [<file>]` | Creates a new version and notifies the peers |
| `git shared update [<repo>] [<file>]` | Receives and applies the latest version, also in another repository (`<repo>`); `--peers` also updates and commits every peer; `--ours` / `--theirs` keeps one version, `--abort` gives up a merge; `--to <version>` goes to another version, also an older one, only here |
| `git shared wait [--timeout <seconds>] [<file>...]` | Waits until a peer announces a new version, says which file and which peer, and exits; receives nothing, the next step is `update`. Exit code 2 when the timeout expires |
| `git shared push [<remote>] [<file>]` | Remote: sends the published versions to the creator; the first time, `<remote>` becomes the creator |
| `git shared pull [<file>]` | Remote: receives the versions of the creator, then `update` |
| `git shared crown [<remote>] <file>` | Remote (beta): moves the authority of the file to another remote (default: your own `origin`), the creator stays; `--restore` goes back to the creator, `--accept` / `--reject` decide a change received |
| `git shared verify [--strict] [--creator <url>] [--base <rev>] [<file>...]` | Remote, for CI: exit code 1 if a shared file of the commit was changed on an old version (see [Checking in CI](#checking-in-ci-git-shared-verify)) |
| `git shared branch <file> [-a\|-rm <branch>]` | Chooses the branches where the file is shared; on the others it is a regular file |
| `git shared prune [-n] [--one-way]` | Removes peers that were deleted or no longer share the file; with `--one-way`, also those that do not list this repository |
| `git shared relocate [--copy]` | Tells the peers that the repository was moved or copied |
| `git shared lang [en\|it]` | Language of the manual |

Each command has its own page: `git shared <command> --help`. The same pages are in the [`help/`](help/) folder (Italian in [`help/it/`](help/it/)).

## States

| State | Meaning | What to do |
|---|---|---|
| aligned | You have the latest version | Nothing |
| new version to apply | There is a newer version | `git shared update` |
| applied, to commit | You applied it with `update`, the commit is missing | `git commit` |
| to publish | You have a change, or a merged version, the peers don't have | `git shared publish` |
| diverged | You and a peer changed the file separately | `git shared update`, if you want to |
| merge in progress | `update` found a conflict | Fix it, `git add`, `git shared update`; or `git shared update --ours` / `--theirs` |
| pending commit | `set`, `link`, `unlink` or `mv` not committed yet | `git commit` or `git restore` |
| suspended on this branch | On this branch the file is not shared | Nothing, or `git shared branch` |
| unlinked | The repository declares the file but doesn't know the peers (e.g. a clone) | `git shared link` |
| inconsistent | File renamed without `git shared mv` or deleted, or `.gitshared` edited by hand | `git shared mv`, `git shared unlink` or `git restore .gitshared` |



## Remote repositories

The file and its history on a remote too, with the familiar _push_ and _pull_.

There is no server, everything is distributed: git shared uses the transport of git and the permissions of the hosting. Only the version history of the file travels, never the project.

> [!Note]
> On GitHub the main flow is tested: `push`, `pull` and `status --remote`. Sovereigns, heirs and signatures, described below, are in **beta**: sovereigns and heirs are tested only between repositories on the same machine; permissions, credentials and GitLab are not tested yet.

### The creator

Each file gets a **creator**: the remote repository of its first `git shared push`. Its URL is stored in the version history of the file, so whoever has the file knows where new versions come from. Whoever can write to the creator sends new versions there; everyone receives from it.

```mermaid
flowchart LR
    C[("Creator<br/>github.com/you/A<br/>official history of common.h")]
    A["Repository A<br/>can write"]
    B["Repository B<br/>can write"]
    R["Repository R<br/>read only"]
    A -- "git shared push" --> C
    B -- "git shared push" --> C
    C -- "git shared pull" --> A
    C -- "git shared pull" --> B
    C -- "git shared pull" --> R
```

As in git, the network is used only when you ask: `publish`, `update` and `status` stay local; `push` sends to the creator, `pull` receives from it and applies, `status --remote` checks for something new.

```bash
# Repository A: its remote becomes the creator of common.h
git shared push origin common.h

# Any other repository: see what the creator shares, and link the file
# by name (the URL must be the authority of the file: its creator, or
# the sovereign that took its place)
git shared ls https://github.com/you/A
git shared link -c https://github.com/you/A common.h inc/common.h

# From a repository that only has a copy of the file, link it by signed
# ID <uuid><birth> (shown by 'git shared ls' and 'git shared status'):
# the birth is the version with which the file entered the remote, so a
# repository with another file under the same ID is refused
git shared link -c https://github.com/someone/copy 0f8c3e5a9b2d4c71a6e0d9b8c7f612349b7d3e0c41a6e0d9b8c7f612340f8c3e5a9b2d4c inc/common.h

# From then on: publish locally, then push to the creator
# (if you can write there) and a copy to your own remote
git shared publish
git shared push

# Receive and apply the versions of the creator
git shared pull -c
```

Whoever cannot write to the creator is a **reader**: their version stays with them, locally and on their own remote, and git shared does not deliver it. To propose a change, a reader can open a pull request on the authority's repository (the creator, or its sovereign: see below), like for any other file there.

### What if the creator is gone? (beta)

The creator never changes: it is the fixed remote identity of the file. But its repository may get deleted, or you may no longer reach it. Nothing is lost, because every repository that uses the file keeps its whole history; only the meeting point is lost. git shared lets you choose a new one: the **sovereign**, while the creator stays unchanged. The remote the versions come from and go to, the creator or the last sovereign, is the **authority** of the file.

Three rules make this work:

- **The heirs.** The first two repositories that push the file to the authority from their own remote, and have write permission there, become its **heirs** (Adam and Eve). Their addresses travel in the version history, so every repository knows them up front, and `git shared status` lists them. A **house** is an owner on a hosting service: for example, `github.com/you/A` and `github.com/you/B` both belong to the house `github.com/you`. The two heirs come from different houses, to protect against the worst case: an account gets deleted and all its repositories go with it. Each new sovereign gets its own heirs in the same way. To exclude your remote from the heirs: `git config shared.heir false`.
- **The user decides.** There is no way to tell a remote that is gone from one that is temporarily not answering, so no remote becomes the authority automatically. When the authority stops answering, `push` tells an heir that it can take over with `git shared crown <file>` (without a remote, `crown` crowns your own `origin`).
- **The others find the new sovereign by themselves, and decide.** When the authority does not answer, `git shared pull` tries the heirs in order of succession. When one of them has crowned itself, `pull` shows it and asks whether to follow it; in a script or CI it stops with the command to run, `git shared crown <url> <file>`. Finding the new sovereign is automatic, following it is not: a change of authority has to be accepted by the user. An authority that answers but no longer has the file is not gone: `pull` says so and does not look for heirs.

```mermaid
sequenceDiagram
    participant C as Creator github.com/you/A
    participant H as Remote of X, heir 1 github.com/anna/X
    participant X as Repository X
    participant Y as Repository Y
    Note over C: deleted: push and pull get no answer
    Note over X,Y: both know the heirs: they are in the history
    X->>C: git shared push
    Note over X: "you are heir 1: git shared crown common.h"
    X->>H: git shared crown common.h
    Note over H: sovereign: versions now come from here and go here
    Y->>C: git shared pull: no answer
    Y->>H: tries heir 1: it has crowned itself
    Note over Y: asks whether to follow it
    H->>Y: the new versions
```

The order of succession is that of an inheritance: first the heirs of the authority, then its siblings, then up the tree to the creator.

```mermaid
flowchart TD
    C["Creator<br/>github.com/you/A"] --> B["heir 1<br/>github.com/you/B"]
    C --> D["heir 2, now sovereign<br/>github.com/anna/D"]
    D --> G["heir 1<br/>github.com/marco/G"]
    D --> H["heir 2<br/>github.com/sara/H"]
```

If D stops answering, `pull` tries G, then H, then B.

The heirs are a suggestion, not an obligation. Whoever can write to any other remote can make it the sovereign with `git shared crown <remote> <file>`; the others follow it with the same command and its URL, without write permission. `pull` points out a sovereign that is not an heir, with the command to follow it, but does not follow it by itself. A change of authority that reaches you from a local peer, or from the authority itself, waits until you accept it (`git shared crown --accept`) or refuse it (`--reject`).

Note that the creator can always come back. `git shared status --remote` points it out, and `git shared crown --restore` lets you follow it again. A sovereign that was one of its heirs can also give the crown back, and all its readers go back with it.

### Signatures (beta)

A file can be born **signed**: from then on each of its versions is a commit signed with the SSH key of whoever creates it, and whoever gets it from the remote takes it only if the signature comes from an admitted key. You choose it once, at the first push:

```sh
git config user.signingKey ~/.ssh/id_ed25519   # the key you already use for GitHub
git shared push --sign origin common.h
```

The admitted keys (the **signers**) travel with the file, like the creator and the heirs. The first one is yours, written in the birth of the file: the signed ID guarantees it, so nobody has to trust the first key they see. A file born without `--sign` stays without signatures.

```sh
git shared signers common.h                        # the keys of the file
git shared signers add ~/keys/eva.pub common.h     # admit an editor (only the authority)
git shared signers remove ~/keys/eva.pub common.h  # revoke it
git shared push
```

- Having just an access token is no longer enough to publish: a version pushed that way is not signed by an admitted key, `pull` does not take it and `status` shows it. The file stays at the last valid version.
- An heir brings its own key, which signs nothing until a signer **ratifies** it: `push` and `publish` ask (`ratify? [y/N]`), or use `git shared signers ratify <url> <file>`. If the answer is no (`signers remove`), the heir leaves the line of succession.
- A ratified heir who takes the crown signs with a key that is already admitted. A sovereign outside the line does not: the change waits for your decision (`crown --accept` or `--reject`), and `status` says it is not signed. The last word is always yours.

It takes git 2.34 and `ssh-keygen` (Git for Windows has it). The details are in `git shared signers --help`.

### Checking in CI: git shared verify

The hooks of git shared only warn, and only on the machines where it is installed. The merge of a pull request happens on the hosting, where no hook runs: a pull request can bring in a shared file changed on an old version, and nobody notices until the next `git shared status`. `git shared verify` closes this gap. Add it to the CI (continuous integration) of your project, and such a pull request fails before the merge. Only the CI needs git shared; the developers' commits are not slowed down.

verify changes nothing in the repository and needs no `link`: it works in the fresh clone of a CI job. It takes the version chain from `origin`, follows it to the authority of the file (the creator, or its sovereign), and compares:

| The shared file in the commit | verify |
|---|---|
| is the latest version | ok |
| was changed on the latest version (the normal pull request; publish after the merge) | ok, with a warning that the change will go to the authority; **fails** with `--strict` |
| is in a chain that does not have the birth written in `.gitshared` (another file with the same ID) | **fails** |
| has another ID or birth in `.gitshared` than the base branch (with `--base`) | **fails** |
| was not changed, but a newer version exists | ok, with a warning |
| was changed on an old version | **fails**: `git shared pull -c` (it merges), then `git shared push` |
| is declared in `.gitshared` but missing from the commit | **fails** |
| cannot be checked (no chain on `origin`, the authority cannot be reached or is private) | ok, with a warning; **fails** with `--strict` |

A change of authority (`git shared crown`) is followed even if nobody accepted it in your repository, otherwise CI would compare with a version that no longer moves; a warning then names the new authority, so that you decide with `git shared crown --accept` or `--reject` before updating.

What your project needs:

1. **The version chain on your own remote.** After linking the file, run `git shared push` once: it copies the chain to `origin` for whoever clones the repository, CI included. If `origin` is the creator itself, there is nothing to do. Otherwise, tell verify where the chain is: `git shared verify --creator <url>`.
2. **The whole history in the CI clone.** verify finds the version the commit starts from in the history of the file. `actions/checkout` fetches one commit by default: set `fetch-depth: 0`. In a shallow clone verify fails with an error that says so.
3. **Read access to the creator.** If the creator is private, give the CI job a token that can read it. verify never asks for a password.

Example for GitHub Actions, in `.github/workflows/shared.yml` (a Windows runner, with the executable of [`dist/windows/`](dist/windows/); on Linux, build from the sources with `make && make install`):

```yaml
name: shared files
on: [push, pull_request]

jobs:
  verify:
    runs-on: windows-latest
    steps:
      - uses: actions/checkout@v4
        with:
          fetch-depth: 0            # verify needs the history of the file
      - name: Install git shared
        shell: bash
        run: |
          mkdir -p "$HOME/bin"
          curl -sSfL -o "$HOME/bin/git-shared.exe" \
            https://github.com/AcAjoInox/Shared-Files-for-Git/raw/main/dist/windows/git-shared.exe
          cygpath -w "$HOME/bin" >> "$GITHUB_PATH"
      - name: Check the shared files
        run: git shared verify --base origin/${{ github.base_ref || 'main' }}
```

**Protect `.gitshared` and the shared files.** Whoever changes `.gitshared` in a pull request could point the file to another chain, and whoever changes the shared file changes what goes to the authority at the next push. `verify --base` catches the first; for both, ask the hosting for the approval of someone you trust, with `CODEOWNERS`:

```
.gitshared         @you
inc/common.h       @you
```

In GitLab CI the same command goes in a job of `.gitlab-ci.yml`, with `GIT_DEPTH: 0`. To make the check mandatory, mark the job as required in the branch protection of the repository. Options: `--strict` turns every "cannot be checked" into a failure, so that an expired token does not leave CI green forever (a file shared only between local repositories has no chain on `origin`: with `--strict`, name the files to check, `git shared verify --strict inc/common.h`). Details: `git shared verify --help`.

## The map: git shared maps

When a file is shared by many repositories, `git shared maps` shows the whole picture. It starts from this repository, follows the peers of each shared file, then the peers of the peers, and prints one row per repository and one column per file: the state of the file there and its latest version, the short name that `git shared log` shows. Two repositories with the same name have the same version; `-` means the repository does not share that file.

```
$ git shared maps --local
3 repositories, 2 shared files, from C:/work/A

            common.h          util.h
* .         aligned 25ee2ca   aligned 82a93d9
  ../B      aligned adfc732   -
  ../C      aligned 25ee2ca   to-publish 82a93d9

anomalies:
  common.h: this repository has a version announced by ../B, not received yet (git shared update)
  common.h: ../C has a version announced by ../B, not received yet (git shared update)
```

Below the table it lists what may be wrong: a peer that does not list the other one back, a peer that no longer exists or no longer shares the file (`git shared prune`), versions announced and not received, versions to merge, commands waiting for a commit, missing version chains, changes of authority to decide.

For the files shared through a remote, the remote part shows where their official versions come from, as the version chain here says it: the authority and when it was last seen, the tree of creator, sovereigns and heirs (see [Remote repositories](#remote-repositories)) with the order in which the heirs are tried if the authority stops answering, and the history of the changes of authority. Files with the same tree are shown together.

```
$ git shared maps --remote
remote: 1 shared file with a creator, 1 authority tree

p.h
    authority  github.com/anna/D
        p.h  same version, seen 2026-11-28 19:55
    tree
        creator github.com/luca/A
        |-- 1 github.com/luca/B [2]
        `-- 2 github.com/anna/D (sovereign, authority)
            `-- 1 gitlab.com/marco/G [1]
    history
        2026-11-21  creator github.com/luca/A
        2026-11-24  authority -> github.com/anna/D

no anomalies
```

Without options `git shared maps` shows both parts (`--all` is the default); `--local` and `--remote` ask for one. If no file has a creator yet, the remote part is only a note at the end that says so.

When the repositories do not all have the same latest version of a file, a `VERSIONS` section follows the table: for each such file, the versions, who has each one, and how it compares with the version of this repository (`2 behind`, `1 ahead`, `diverged`), with the repositories that wrote the difference. Two lines close each file: how much history every repository has, and the version that contains all the others, if there is one. The answer comes from the coordinates each version carries (see `git shared compare`): the history of the other repositories is not read.

When a repository holds the mutex of a file (see [Local Use AI Agents](#local-use-ai-agents)), an `M` follows its version in the table and a `MUTEX` section says, for each such file, who holds it, until when, and who waits in the queue.

It changes nothing, here or in the other repositories: it only reads, with `git shared status --porcelain --no-receive` and `git shared log --porcelain --no-receive` in each of them, and never uses the network. The readers of a remote file stay invisible: only the editors that became heirs or sovereigns appear.

`maps` is a separate program, `git-shared-maps`. Install it next to `git-shared`. For its manual: `git shared maps --help`.

## Files that change together: git shared group

A header and its source must change together, but each shared file has its own versions. A **group** says which versions go together: a version of the group is the exact combination of versions of its files that somebody tried and declared good.

```bash
# Where the files are born: make the group of files that are already shared
git shared group create -c can/can.group can/can.h can/can.c

# In another repository: link the whole group
git shared group link -c ../A/can/can.group

# After a change to the files, committed and tried: declare a new version
# of the group (it publishes the changed files too)
git shared group publish -c --label v1.1 --note "HIL test ok"

# In the other repository: take it
git shared group update -c
```

```
can/can.group: the files are at the version of the group v1.1, committed:
    can/can.h: e18af20 -> 474f3ae
    can/can.c: ecdbd81 -> 2d32f54
```

- **The group is a file.** `can.group` is a small text file, and a shared file like the others: its new versions arrive in the same way. `git log can/can.group` says which version of the group is in which release of the project.
- **All or none.** `group update` takes every file exactly to the declared version, also back to an older one, with one commit. If a file has changes not committed or not published, it stops before touching anything. `group link` is the same: if one file cannot be linked, everything goes back as it was.
- **The files of a group can change.** `git shared group add` and `rm` declare a new version with one file more or less; `group update` links the new file by itself, and leaves a removed one where it is.
- **The single files stay free.** `git shared update` still takes a file to its latest version, even beyond the group; `git shared group status` says so, and `group update` goes back.
- **No combination by accident.** If two repositories declare two versions of the group in parallel, it is always a conflict: you choose one, or try a new combination and declare it.

Through a remote, push the files before declaring the group, then the group file: `git shared group link -c <url> can.group` links the group and its files from there, and `group update` links a new file from there too. `group` is a separate program, `git-shared-group`, installed next to `git-shared`. For its manual: `git shared group --help`.

## The same code in C and in Python: git shared twin

The same algorithm can live in two files that do not have a byte in common: `crc.c` in the firmware, `crc.py` in the test bench. Over time they drift apart, and no diff can tell. `git shared twin` runs the functions they have in common on the same inputs and says how often they give the same answer, and where they do not:

```
$ git shared twin segwit_addr.c segwit_addr.py
 94% similar    4 of 9 functions compared
                domain not known: every input counts
                5 likely causes in 2 functions

  100%  bech32_decode, decode
   96%  encode
        - Python raises IndexError, C gives a value, always with witver negative
        - Python returns None, C gives a value, always with hrp empty
...
```

- **100% means "no difference found", not "equal".** The inputs come from the types, from the constants written in the code, from the boundary cases and from following the lines that are run, but they are still a sample.
- **Look at the causes before the percentage.** It says how often the two files agree, not how serious a difference is.
- **It runs the code of both files.** Use it only on code you trust.
- **Neither file is the right one.** If they have the same mistake, they agree.

With `-v` it shows an example of each cause; with `--domain <file>` it counts only the inputs a function is meant for, and the others apart; `--porcelain` is for scripts and for agents. The two files can be anywhere, also outside a repository.

Inside a repository it remembers the last comparison, only locally: if nothing has changed it answers at once, and after a fix it first says which differences are solved.

It needs Python 3.12 or later and `gcc` with `gcov`. `twin` is a separate program, `git-shared-twin`. For its manual: `git shared twin --help`.

## Performance

The same commands on the three systems, with git 2.56.1 (last updated December 2026). Every command starts the same number of git processes on Windows, Linux and macOS: the column *git processes* counts them.

| Command | Scenario | git processes | Windows | Linux | macOS |
|---|---|---:|---:|---:|---:|
| `git shared status` | 1 shared file, aligned | 4 | 82 ms | 6 ms | 23 ms |
| `git shared status` | 20 shared files | 4 | 130 ms | 28 ms | 39 ms |
| `git shared status` | receives 20 files from a peer | 6 | 398 ms | 92 ms | 111 ms |
| `git shared status` | a file shared with 32 peers | 4 | 89 ms | – | – |
| `git shared status --peers` | 32 peers | 4 | 96 ms | – | – |
| `git shared status` | repository with 100,000 commits | 5 | 95–140 ms | – | – |
| `git shared publish` | to 32 peers | 8 | 171 ms | 18 ms | 68 ms |
| `git shared update -c` | one new version from a peer | 11 | 223 ms | 25 ms | 64 ms |
| `git shared update -c` | with a clean merge | 17 | 343 ms | 37 ms | 115 ms |
| `git shared link -c` | to a small group | 35 | 666 ms | 61 ms | 197 ms |
| `git shared update --peers` | 32 peers to update | 101 | 902 ms | 126 ms | 327 ms |
| `git shared update --peers` | 32 peers already aligned | 5 | 143 ms | – | – |
| **Remote** | | | | | |
| `git shared status` | file with a creator, no network | 8 | 122 ms | – | – |
| `git shared status --remote` | | 12 | 233 ms | – | – |
| `git shared push` | one version | 18 | 463 ms | 31 ms | 195 ms |
| `git shared pull -c` | one version | 25 | 517 ms | 48 ms | 205 ms |
| `git shared link -c <url> <id>` | | 34 | 692 ms | – | – |

How they were measured:

- **Windows**: Windows 11, by hand, on a machine with nothing else running. Each figure is the median of 7 runs, the best one recorded so far.
- **Linux and macOS**: one run of the GitHub workflow `prestazioni` (Linux on x86_64, macOS on arm64). GitHub's runners are shared virtual machines, so these times are only a hint. A dash means a figure not reported here yet.
- **Remote**: with GitHub, add the network on top: in our trials a command that uses it took 2 to 7 seconds, like a `git fetch` or a `git push`. Only `push`, `pull`, `status --remote`, `link <url>`, `ls` and `crown` use the network; everything else stays local.

`status` does not read the history of the project, so it does not slow down as the repository grows.

### Why Windows is slower

git shared does its work through git, and git runs as separate processes: from 4 for a `status` up to about 100 for `update --peers` on 32 peers. On Linux and macOS starting a process is cheap. Git was born on Linux: on Windows it runs through a compatibility layer that emulates what Linux offers, and pays for it in performance. The result is a cost per git process of about 20–26 ms on Windows, against 1.5 ms on Linux and 3–6 ms on macOS; `git --version` alone takes about 30 ms on Windows and 1 ms on Linux.

So on Windows almost all the time goes into starting processes, and using fewer of them is what makes things faster. We have worked on cutting their number as much as possible, so that git shared is pleasant to use on Windows too. There is still some way to go. Not measured yet: files with signatures.

### Measuring it yourself

The measurements are scripts in `test/prestazioni/`: `sh test/prestazioni/run.sh` runs them all, and each figure comes with the number of git processes the command starts. The workflow `prestazioni`, started by hand from the Actions tab, runs the same scripts on Linux and macOS.

## Limits of Shared Files for Git

- At most 32 local peers per file.
- The extension must be installed on every machine that publishes or applies versions. Anyone without it uses the repository as usual, and the shared file is just a regular file.

## Local Use AI Agents

Several AI agents work on the same machine, each one in its own project, and the projects have shared files in common. `git shared` lets them work on those files in turn, without conflicts and without an external orchestrator: no agent directs the others, and the rules are the same for everyone.

Two things make it work. `git shared wait` lets an agent sleep until something changes, instead of asking again and again. And a **mutex** for each shared file says whose turn it is to change it.

### The mutex

The mutex of a file is like a baton that one repository holds at a time; the others wait in a queue, in the order they asked. Whoever holds it starts from the latest version, and nobody else publishes in the meantime: every version follows the previous one, so there is nothing to merge.

```
git shared lock include/common.h      # take the mutex, or join the queue
git shared update -c                  # get the latest version
# change the file and commit it
git shared publish                    # tell the other repositories
git shared unlock include/common.h    # pass the mutex to the next in the queue
```

| Command | What it does |
|---|---|
| `git shared lock <file>...` | Takes the mutex. If another repository holds it, joins the queue and exits with code 2, saying who holds it and how many are ahead. If this repository already holds it, renews it |
| `git shared lock --wait [--timeout <seconds>] <file>...` | Like `lock`, but waits in the queue until the mutex is yours |
| `git shared unlock <file>...` | Releases the mutex: it goes straight to the first repository in the queue. From a repository in the queue, withdraws the request |
| `git shared unlock --next <repo> <file>...` | Passes the mutex to that repository, a peer of the file, ahead of the queue: "I changed the contract, now it is your turn" |
| `git shared wait [--timeout <seconds>] [<file>...]` | Sleeps until a peer publishes a new version, or until a mutex asked with `lock` is passed to this repository |
| `git shared status` | Also shows, for each file, who holds the mutex, until when, and the queue |
| `git shared maps` | The same for the whole group, in a `MUTEX` section, and what goes wrong: repositories that wait for each other, a repository that looks at another mutex folder, a repository that holds the mutex or waits for it but is gone |
| `git shared live` | Stays on and shows the group in a page in the browser, as things happen: repositories and files as a graph, the holder of each mutex grown, the queue, the repositories behind, the versions that travel, the repositories that wait for each other. The page is served by `live` itself on `127.0.0.1`, with a token in its address; `--porcelain` prints the same as lines instead. With `GIT_SHARED_ACTOR=<name>` in the environment of each agent, it says which agent did what |

What to know:

- **It expires.** A repository keeps the mutex for 10 minutes from when it gets it; `lock` again renews it. An agent that crashes or forgets does not block the others for longer than that: the mutex goes to the next in the queue.
- **Only `unlock` releases it.** `publish` does not, so an agent can publish, test, fix and publish again in the same turn.
- **It is an agreement, not a wall.** The shared file stays a regular file, and `publish` and `update` neither look at the mutex nor change it. A person can publish without taking it, and takes the risk of two versions to merge, as always; the agents find the new version at their next `update` and check their work again.
- **It gives order, not correctness.** If it is skipped or expires, nothing breaks: two versions diverge and `update` merges them, as it does without the mutex.
- **Where it is.** In a folder of the user on this machine, outside the repositories (on Windows `%LOCALAPPDATA%\git-shared\mutex`, elsewhere `~/.local/state/git-shared/mutex`), one small file for each shared file. The folder exists only while somebody holds a mutex or waits for one. Agents that do not see the same folder, because they run as another user or in a container, need one they all see: `git config --global shared.mutexDir <absolute path>`. If two repositories use different folders, `lock` notices and says so.
- **Limits.** Only between repositories on the same machine, on a local disk. A secondary worktree (a repository whose `.git` is a file) cannot use the mutex and gets no notices. An agent that takes two files in two separate commands can block another one that takes them in the opposite order until one mutex expires: take them in one command, `git shared lock a.h b.h`.

Details: `git shared lock --help`, `git shared unlock --help`, `git shared wait --help`.

**N.B.**: the commands introduced here are meant to be used by your agents, not run by hand. The next section suggests how to tell your agents about the `git shared` commands dedicated to them.

### Tell your agents

An agent reads the instructions of the project it works in. If you use AI agents locally on several projects in parallel that have shared files in common, **add the content of [doc/AGENTS.md](doc/AGENTS.md) to the instruction file of each project** (`AGENTS.md`, `CLAUDE.md` or whatever your tool reads). It is a short block that explains the cycle above to the agent: always release the mutex, check its work again when a new version arrives, take any versions that arrived before finishing and check the code that uses the file again, stop and report when it finds a conflict.

### Your agents in real time: git shared live

While your agents work, `git shared live` shows you the workflow in an interactive view: open it in any one of the projects and it follows the work of the whole group of agents, in a page in the browser.

![git shared live: five projects, two shared files, two agents at work](doc/live.png)

*Five projects share `common.h` and `api-contract.yaml`. The agent of `bootloader` is changing `common.h`, the one of `app-ui` waits for it (1 in the queue) while it changes `api-contract.yaml`. `hal` has just published a new version of `common.h` and passed the turn: `firmware`, `test-bench` and `app-ui` have not taken it yet (dashed lines).*

```
$ git shared live
git shared live: http://127.0.0.1:52817/?t=3f9c0e...
Ctrl-C to stop.
```

The page shows the projects and their shared files as a graph, and moves as the agents work: which agent is changing which file and how much time its mutex has left, who waits in the queue and in what order, the new version that travels to the others when an agent publishes, the turn that passes to the next one, the projects that are behind because their agent has not taken the latest version yet. On the side, one line per event: who took the turn, who published, who got the new version. If two agents end up waiting for each other, it says so. Give each agent a name with `GIT_SHARED_ACTOR=<name>` in its environment, and the page says which agent did what.

It only watches: it changes nothing in the projects, never uses the network, and starts no process while nobody does anything. Every `git shared` command that changes something writes one line in `.git/shared/events` of its project, and `live` follows those lines. The page is served by `live` itself, only on `127.0.0.1`, with a random token in its address. It works without agents too, but it is made for them: your own changes you already know.

Options: `--no-browser` prints the address without opening it, `--port <n>` chooses the port, `--porcelain` prints the events as lines for a script, without the page; `&demo` added to the address shows a simulated group. `live` is a separate program, `git-shared-live`, installed next to `git-shared`. For its manual: `git shared live --help`.

## FAQ and alternatives

### How do I share a single file between multiple Git repositories?

Make it shared in one repository with `git shared set <file>`, link it from the others with `git shared link`, which gives them a real copy of the file, and from then on use `git shared publish` and `git shared update` to move new versions around. See the [two-minute tour](#two-minute-tour). The path can be different in each repository.

### What if only part of a file is common?

Share only that part, as a file of its own, and include it from the file of each project. The additions of a project stay in its own file, so the shared one stays *aligned* instead of being always *to publish*. Most languages and formats have a way to include a file:

- C and C++: `#include "common.h"`; Python: `import`; shell: `source common.sh`
- Make: `include common.mk`; CMake: `include(common.cmake)`; GNU ld linker scripts: `INCLUDE common.ld`
- Git config: `[include] path = ...`; OpenSSH config: `Include`
- Some JSON and YAML files have their own: `extends` in `tsconfig.json`, `include:` in `.gitlab-ci.yml`

When the format has no include (plain JSON, INI), build the file from the two parts in a build step, for example `jq -s '.[0] * .[1]' common.json local.json > config.json`: the shared file is `common.json`, and `config.json` is a build output.

### Why not a git submodule?

A submodule brings in a whole repository, not a single file, and it lives in its own folder at a fixed path. For one header you would need a repository just for that file, and every clone needs `git submodule update`. Changes are made and committed inside the submodule, then recorded again in the parent project. Here the file is a regular file of each project, at the path each project prefers.

### Why not git subtree?

A subtree copies a whole folder into the project and mixes its history with the project's. Sending a change back to the other projects takes `git subtree split` or `git subtree push` by hand, and the other projects must remember to pull it. Here each shared file has its own small history, and the peers are told that a new version exists.

### Why not a symlink?

A symlink points to a path on one machine, so it breaks in a clone or on another computer, and the file it points to is outside the repository. On Windows, Git checks symlinks out as plain text files unless `core.symlinks` is enabled, and creating them needs Developer Mode or administrator rights.

### Why not copy the file by hand, or with a script?

That is exactly how copies drift apart: nobody knows which one is the newest, and a change made in one project is lost when another copy is pasted over it. Here every version is recorded in the file's history, and two independent changes are merged like `git merge`, never overwritten.

### Do the other developers need the extension?

Only those who publish or apply new versions. For everyone else the shared file is a regular file: they clone, build and commit as always. To check every pull request without installing it on every machine, install it only in CI: see [Checking in CI](#checking-in-ci-git-shared-verify).

### Does it work with GitHub or GitLab?

The first release works between repositories on the same machine and through remote repositories: see [Remote repositories](#remote-repositories). Sovereigns, heirs and signatures are in beta: feedback is welcome, on these above all.

## How it was made

The code was written entirely by an AI model, under human supervision. Ideas, requirements, testing and debugging are driven by human.

## License and contact

Released under the [MIT](LICENSE) license.

"Shared Files for Git" is an independent project and is not affiliated with or endorsed by the Git project. Git and the Git logo are either registered trademarks or trademarks of Software Freedom Conservancy, Inc., corporate home of the Git project, in the United States and/or other countries.

For questions or reports: lucamurani@gmail.com
