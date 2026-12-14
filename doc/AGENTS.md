## Shared files (git shared)

Some files of this repository are shared with other repositories on this
machine, where other agents may be working at the same time. They are listed
in `.gitshared`; `git shared status` shows their state. Follow these rules
for those files only. Every other file is yours as usual.

### Before you change a shared file

Take its mutex, get the latest version, change, commit, publish, release:

```
git shared lock <file>        # exit 0: the mutex is yours
git shared update -c          # get the latest version
# change the file, then commit it
git shared publish            # tell the other repositories
git shared unlock <file>      # always
```

- Never change a shared file without its mutex.
- If `git shared lock` exits with 2, another repository holds the mutex and
  this one is now in the queue. Do other work and come back later, or run
  `git shared lock --wait <file>` to wait for your turn.
- The mutex expires after 10 minutes. If the work takes longer, run
  `git shared lock <file>` again to renew it.
- Keep the mutex only while you work on that file. Do not start other tasks
  while you hold it.

### Always release

- Run `git shared unlock <file>` when you are done, also when the change
  failed or you decided not to publish.
- Release before you stop to ask a person a question. Do not end your turn
  holding a mutex.
- If `git shared unlock` says the mutex expired, another repository may have
  published in the meantime: run `git shared update`, check your change
  against the new version, and publish again if needed.
- When your change concerns one project in particular, pass it the turn:
  `git shared unlock --next <path of that repository> <file>`.

### When something arrives

- `git shared wait` blocks until another repository publishes a new version,
  or until a mutex you asked for is yours. Use it instead of polling
  `git shared status`.
- After it returns, run `git shared update -c`, then read the shared files
  that changed and check again whatever you built on them. A person may
  have changed a file without taking the mutex.
- `git shared wait --timeout 300` returns with exit code 2 after five
  minutes: then run `git shared update --scan -c`, in case a notice was lost.

### Conflicts

- If `git shared update` reports a conflict, stop. Do not resolve it by
  yourself and do not use `--ours` or `--theirs`: release the mutex if you
  hold it, and report the conflict to the person you work for.

### What not to do

- Do not edit `.gitshared` by hand.
- Do not delete or edit anything under `.git/shared`.
- Do not use `git shared push`, `pull` or `crown` unless you are asked to:
  they concern remote repositories.
