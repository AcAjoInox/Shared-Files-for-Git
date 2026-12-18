## Shared files (git shared)

Some files of this repository are shared with other repositories on this
machine, where other agents may be working at the same time. They are listed
in `.gitshared`; `git shared status` shows their state. Follow these rules
for those files only. Every other file is yours as usual.

### Before you change a shared file

Take its mutex, get the latest version, change, check, commit, publish,
release:

```
git shared lock --wait <file>   # waits for your turn; exit 0: the mutex is yours
git shared update -c            # get the latest version
# change the file
git diff -- <file>              # check that the change is what you meant
# commit the file
git shared publish              # tell the other repositories
git shared unlock <file>        # always
```

- Never change a shared file without its mutex.
- `git shared lock --wait` blocks while another repository holds the mutex,
  then gives it to you. To put a limit on the wait add `--timeout <seconds>`:
  on expiry the exit code is 2 and this repository stays in the queue.
- Without `--wait`, `git shared lock` exits at once: 0 if the mutex is
  yours, 2 if another repository holds it and this one is now in the queue.
  Use this form only when you have other work to do in the meantime.
- The message "N waiting before it" counts the repositories that will get
  the mutex before this one, not counting the one that holds it now.
- The mutex expires 10 minutes after you get it. If the work takes longer,
  run `git shared lock <file>` again to renew it.
- You may publish more than once while you hold the mutex, if one task needs
  several versions. Do not start unrelated tasks while you hold it.

### Check before you publish

- Always look at `git diff -- <file>` before you commit a shared file: the
  others will build on what you publish. An edit that silently did nothing,
  or did only part of the change, is the most common mistake.
- On Windows the working copy of a text file may have CRLF line endings.
  Edits that match a whole line or its end (`sed`, regular expressions) can
  fail to match: check the result, or use an edit that does not depend on
  line endings.
- If the file has rules of its own (counters, totals, an order), read the
  whole file after `git shared update -c` and keep them true in your version.

### Always release

- Run `git shared unlock <file>` when you are done, also when the change
  failed or you decided not to publish.
- Release before you stop to ask a person a question. Do not end your turn
  holding a mutex. `git shared status` shows a line `mutex` if you do.
- If `git shared unlock` says the mutex expired, another repository may have
  published in the meantime: run `git shared update`, check your change
  against the new version, and publish again if needed.
- `git shared unlock --next <path of a repository> <file>` passes the mutex
  to that repository ahead of the queue. Use it only when you are told that
  a given project must act next; otherwise let the queue decide.

### When something arrives

- `git shared wait` blocks until another repository publishes a new version,
  or until a mutex you asked for is yours. Use it instead of polling
  `git shared status`.
- After it returns, run `git shared update -c`, then read the shared files
  that changed and check again whatever you built on them. A person may
  have changed a file without taking the mutex.
- One `git shared update` can bring several versions at once.
  `git shared log <file>` lists them, the latest first.
- `git shared wait --timeout 300` returns with exit code 2 after five
  minutes: then run `git shared update --scan -c`, in case a notice was lost.

### Before you finish

Other repositories may have published while you worked. Their versions are
announced here but not applied: until you take them, this repository keeps
the old file, and your code was checked only against it.

- Before you end your task, run `git shared status`. A shared file in state
  `new version to apply` has versions you have not taken.
- Take them with `git shared update -c`. It changes only this repository,
  so you do not need the mutex.
- Look at what arrived: `git show -- <file>` shows the commit that
  `update -c` just made. Then check the code of this repository that uses
  the file (what includes or reads it, the build, the tests) and fix your
  own code if it no longer fits. Do not change the shared file for this
  without its mutex.
- If the new version needs work you cannot do now, say so in your report
  to the person you work for, with the version (`git shared log <file>`).
- If `git shared update` reports a conflict, stop: see below.
- Do the same when you start a task: begin from the latest versions.

### When something is wrong

- You published a version that is wrong or incomplete: take the mutex again,
  run `git shared update -c`, fix the file on top of the latest version, and
  publish. Never rewrite or delete a published version.
- The file contains something wrong left by another repository: do not fix
  the parts that belong to others. Do your own part correctly, and report
  what you found to the person you work for.
- `git shared update` reports a conflict: stop. Do not resolve it by
  yourself and do not use `--ours` or `--theirs`: release the mutex if you
  hold it, and report the conflict to the person you work for.

### What not to do

- Do not edit `.gitshared` by hand.
- Do not delete or edit anything under `.git/shared`.
- Do not use `git shared push`, `pull` or `crown` unless you are asked to:
  they concern remote repositories.
- Do not work in the folders of the other repositories, and keep your
  temporary files in a folder of your own.

## The same code in C and in Python (git shared twin)

Use it when you port a file from C to Python or back, or change one of two
files that must behave alike. It runs the functions of both files on the
same inputs, so use it only on code of this project.

```
git shared twin --porcelain <file.c> <file.py>
```

- Exit code: 0 no difference found, 1 at least one, 2 nothing could be
  compared, 128 or more an error.
- 100% means that no difference was found, not that the files are equal.
  Never report it as "equivalent".
- Work on the causes, not on the percentage. For each `cause` line, the
  `call` line is the shortest input found, ready to be run in Python;
  `c-output` and `python-output` are the two answers.
- Neither file is the right one by definition. Find out from the
  specification or from the person you work for which answer is meant; do
  not change a file only to raise the percentage.
- Read the `skipped` lines: those functions were not checked at all. Read
  the `note check` lines too: they say what the tool had to guess.
- After a fix run the same command again: the `before` lines, the first to
  come, say which of the differences you saw are solved. Wait for the whole
  answer all the same, because a fix can break something else. When nothing
  is left, run it once more with another `--seed`.
