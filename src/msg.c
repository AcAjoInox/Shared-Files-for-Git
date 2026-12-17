/*
 * msg.c - tabelle dei messaggi.
 */
#include "msg.h"

#include <stdarg.h>
#include <stdio.h>

static const char *const msg_en[] = {
    [MSG_USAGE_MAIN] =
        "usage: git shared <command> [<args>]\n"
        "\n"
        "    set       declare a file of this repository as shared\n"
        "    link      link a shared file of another repository\n"
        "    ls        list the shared files of a remote repository\n"
        "    unlink    stop sharing a file\n"
        "    mv        rename a shared file\n"
        "    status    show the shared files of this repository\n"
        "    log       show the versions of a shared file\n"
        "    compare   compare two versions of a shared file\n"
        "    publish   send new versions to the peers\n"
        "    update    get the new versions and apply them\n"
        "    push      send the published versions to the creator (remote)\n"
        "    pull      get the versions of the creator and apply them\n"
        "    crown     move the authority of a file to another remote\n"
        "    signers   show or change the keys that sign a file\n"
        "    verify    check the shared files in CI: exit code 1 if not ok\n"
        "    prune    forget the peers that no longer exist\n"
        "    branch    choose the branches where a file is shared\n"
        "    relocate  tell the peers that this repository was moved\n"
        "    lang      choose the language of the manual: en or it\n"
        "    help      show the manual\n"
        "\n"
        "Other commands come from separate programs in the PATH:\n"
        "'git shared <name>' runs git-shared-<name>, for example\n"
        "'git shared maps' (git-shared-maps).\n"
        "\n"
        "'git shared <command> -h' shows the options of a command.\n"
        "\n"
        "The manual:\n"
        "    git shared help                overview and list of commands\n"
        "    git shared --help              the same overview, opened by git\n"
        "                                   (installed by make install)\n"
        "    git shared <command> --help    page of a command, for example\n"
        "                                   'git shared link --help'\n"
        "    git shared help <command>      the same page\n"
        "\n"
        "In English or Italian (manuale in italiano):\n"
        "    git shared lang it\n"
        "    git shared lang en\n",
    [MSG_USAGE_HELP] =
        "usage: git shared help [<command>]\n",
    [MSG_USAGE_SET] =
        "usage: git shared set [-c | -m <message>] [--] <path>\n"
        "\n"
        "    -c, --commit      commit .gitshared right away\n"
        "    -m <message>      commit .gitshared right away with <message>\n",
    [MSG_USAGE_LINK] =
        "usage: git shared link [-c | -m <message>] [-f | --merge] [--adopt]\n"
        "                       [--to <version>] [--] <source-file> [<destination>]\n"
        "   or: git shared link [-c | -m <message>] [-f | --merge] [--adopt]\n"
        "                       [--] <url> [<name> [<destination>]]\n"
        "   or: git shared link [-c | -m <message>] [-f | --merge] [--adopt]\n"
        "                       [--from-copy] [--] <url> <uuid><birth>\n"
        "                       [<destination>]\n"
        "\n"
        "    <source-file>     the shared file in the other repository\n"
        "    <url> [<name>]    a file published to a remote, by its name:\n"
        "                      <url> must be its authority; without\n"
        "                      <name>, the only shared file of <url>\n"
        "                      ('git shared ls <url>' lists them)\n"
        "    <url> <uuid><birth>\n"
        "                      a file published to a remote: its creator\n"
        "                      (or a copy) and the signed ID of the file,\n"
        "                      UUID and birth with no separator\n"
        "    --from-copy       from a copy, take its content as it is\n"
        "                      instead of the authority's\n"
        "    <destination>     path in this repository "
        "(default: as in the source)\n"
        "    -c, --commit      commit right away\n"
        "    -m <message>      commit right away with <message>\n"
        "    --to <version>    link it at that version, not at the latest\n"
        "    -f, --force       overwrite an existing <destination> with the\n"
        "                      shared version\n"
        "    --merge           link an existing <destination> that has\n"
        "                      nothing in common with the shared file;\n"
        "                      'git shared update' merges them\n"
        "    --adopt           <destination> is already shared with another\n"
        "                      ID: take the ID of the source\n",
    [MSG_USAGE_MV] =
        "usage: git shared mv [-c | -m <message>] [--] <path> <destination>\n"
        "\n"
        "Rename a shared file. Only here: the peers keep their own path.\n"
        "\n"
        "    -c, --commit      commit the rename right away\n"
        "    -m <message>      commit the rename right away with <message>\n",
    [MSG_USAGE_UNLINK] =
        "usage: git shared unlink [-c | -m <message>] [--] <path>\n"
        "\n"
        "Stop sharing <path>. The file stays, as a regular file.\n"
        "\n"
        "    -c, --commit      commit .gitshared right away\n"
        "    -m <message>      commit .gitshared right away with <message>\n",
    [MSG_USAGE_PRUNE] =
        "usage: git shared prune [-n] [--one-way] [<path>]\n"
        "\n"
        "Forget the peers that no longer exist or no longer share the file.\n"
        "\n"
        "    -n, --dry-run     only show what would be removed\n"
        "    --one-way         also the peers that do not list this repository\n",
    [MSG_USAGE_BRANCH] =
        "usage: git shared branch [<path>]\n"
        "   or: git shared branch <path> (-a | -rm) <branch>\n"
        "   or: git shared branch <path> --reset\n"
        "   or: git shared branch <path> --default (-a | -rm) <branch>\n"
        "                                [-c | -m <message>]\n"
        "\n"
        "Choose the branches where <path> is shared. On the other branches\n"
        "it is a regular file: no warnings, nothing published.\n"
        "\n"
        "    -a, --add <branch>       share the file on <branch> too\n"
        "    -rm, --remove <branch>   stop sharing the file on <branch>\n"
        "    --reset                  go back to the default list\n"
        "    --default                change the default list in .gitshared,\n"
        "                             the one copied by set, link and clones\n"
        "    -c, -m <message>         with --default: commit .gitshared\n"
        "                             right away\n",
    [MSG_USAGE_RELOCATE] =
        "usage: git shared relocate [<old-path>]\n"
        "   or: git shared relocate --copy [<old-path>]\n"
        "   or: git shared relocate --peer <old-path> <new-path>\n"
        "\n"
        "Tell the peers that this repository was moved or copied.\n"
        "\n"
        "    <old-path>   where it was (default: the path it remembers)\n"
        "    --copy       it is a copy of <old-path>: share from both\n"
        "    --peer       a peer was moved: update its path here\n",
    [MSG_USAGE_LANG] =
        "usage: git shared lang [en | it]\n"
        "\n"
        "Show or choose the language of the manual, for all your\n"
        "repositories. Messages stay in English for now.\n",
    [MSG_USAGE_PUBLISH] =
        "usage: git shared publish [<path>]\n"
        "\n"
        "Create the new version and announce it to the local peers. For a\n"
        "file shared through a remote, then run 'git shared push'.\n",
    [MSG_USAGE_UPDATE] =
        "usage: git shared update [-f] [--scan] [-c | -m <message>] [<repo>] [<path>]\n"
        "   or: git shared update --peers [--scan] [-m <message>] [<path>]\n"
        "   or: git shared update --to <version> [-f] [--scan] [-c | -m <message>] [<repo>] [<path>]\n"
        "   or: git shared update (--ours | --theirs) [-c | -m <message>] [<repo>] [<path>]\n"
        "   or: git shared update --abort [<repo>] [<path>]\n"
        "\n"
        "Diverged versions are merged. After a conflict: fix the file,\n"
        "'git add' it and run 'git shared update' again, or keep one\n"
        "version with --ours or --theirs (the only way for a binary\n"
        "file). To give up: 'git shared update --abort'.\n"
        "<repo>, a folder: update that repository without entering it.\n"
        "\n"
        "    -f, --force       overwrite local changes\n"
        "    --peers           also update and commit every local peer\n"
        "    --scan            fetch from every peer, not only from the\n"
        "                      ones that announced a new version\n"
        "    -c, --commit      commit the applied files right away\n"
        "    -m <message>      commit right away with <message>\n"
        "    --ours            finish the merge keeping your version\n"
        "    --theirs          finish the merge taking the other version\n"
        "    --abort           give up the merge in progress\n"
        "    --to <version>    go to that version, also an older one; with '-'\n"
        "                      read '<version> <path>' lines from stdin and apply\n"
        "                      them all or none\n",
    [MSG_USAGE_STATUS] =
        "usage: git shared status [--peers] [--remote | --no-receive]\n"
        "                         [--porcelain] [-z] [--vectors]\n"
        "\n"
        "Show the state of each shared file.\n"
        "\n"
        "    --peers       also show whether each peer has the same version\n"
        "    --remote      first get the latest versions from the creators\n"
        "    --no-receive  change nothing here: announced versions stay notes\n"
        "    --porcelain   stable output for scripts, one line per fact\n"
        "    -z            like --porcelain, each line ending with NUL\n",
    [MSG_USAGE_PUSH] =
        "usage: git shared push [--sign] [<remote>] [--] [<path>]\n"
        "\n"
        "Send the published versions to the creator of each file, and a\n"
        "copy to <remote> (default: origin). The first time, with <remote>\n"
        "and <path>: <remote> becomes the creator of the file.\n"
        "\n"
        "    --sign    first push only: the file is born signed, with your\n"
        "              SSH key (user.signingKey) as its first signer\n",
    [MSG_USAGE_CROWN] =
        "usage: git shared crown [--yes] [<remote>] <path>\n"
        "   or: git shared crown [--yes] --restore <path>\n"
        "   or: git shared crown [--yes] --accept [<url>] <path>\n"
        "   or: git shared crown --reject [<url>] <path>\n"
        "\n"
        "Move the authority of a file, the remote its official versions\n"
        "come from, to <remote> (a remote name or a URL; default: origin):\n"
        "follow it if it already governs the file, otherwise make it the\n"
        "sovereign. The creator never changes.\n"
        "\n"
        "    --restore    follow the line of the creator again\n"
        "    --accept     accept an authority change received\n"
        "    --reject     reject it: its versions are ignored\n"
        "    --yes        do not ask for confirmation\n",
    [MSG_USAGE_PULL] =
        "usage: git shared pull [-f] [--scan] [-c | -m <message>] [<path>]\n"
        "\n"
        "Get the latest versions from the creators, then run\n"
        "'git shared update'.\n"
        "\n"
        "    -f, --force       overwrite local changes\n"
        "    --scan            fetch from every local peer too\n"
        "    -c, --commit      commit the applied files right away\n"
        "    -m <message>      commit right away with <message>\n",
    [MSG_USAGE_HOOK] =
        "usage: git shared hook install\n"
        "   or: git shared hook <event> [<args>]\n"
        "\n"
        "    install    install the hooks in a repository whose shared files\n"
        "               have none yet, and remove the ones no longer used\n"
        "    <event>    called by the hooks; not meant to be run by hand\n",

    [MSG_ERR_UNKNOWN_CMD] = "'%s' is not a git command. See 'git shared -h'.",
    [MSG_SIMILAR_CMD] = "\nThe most similar command is\n",
    [MSG_SIMILAR_CMDS] = "\nThe most similar commands are\n",
    [MSG_ERR_UNKNOWN_TOPIC] = "no help for '%s'",
    [MSG_ERR_UNKNOWN_OPT] = "unknown option: '%s'",
    [MSG_ERR_OPT_VALUE] = "option '%s' requires a value",
    [MSG_ERR_OPT_BAD_VALUE] = "invalid value for '%s': '%s'",
    [MSG_ERR_TOO_MANY_ARGS] = "too many arguments",
    [MSG_ERR_MISSING_PATH] = "missing <path>",
    [MSG_ERR_MISSING_DEST] = "missing <destination>",
    [MSG_ERR_NOT_REPO] =
        "not a git repository (or not inside its working tree)",
    [MSG_ERR_PROC] = "cannot run '%s'",
    [MSG_ERR_READ_GITSHARED] = "cannot read '.gitshared'",
    [MSG_ERR_WRITE_GITSHARED] = "cannot write '.gitshared'",
    [MSG_ERR_GITSHARED_CONFLICT] =
        ".gitshared has a merge conflict: keep the newer base for each file, "
        "then 'git add .gitshared'",
    [MSG_ERR_BASE_MISSING] = "%s: no base in .gitshared: link the file again",
    [MSG_ERR_BASE_NOT_VERSION] =
        "%s: the base in .gitshared is not a version of this file",
    [MSG_ERR_BASE_NEVER] =
        "%s: the base in .gitshared was never in this file's history",
    [MSG_ERR_BASE_BACK] = "%s: the base in .gitshared went back from %s to %s",
    [MSG_ERR_GITSHARED_LOCKED] =
        "'.gitshared.lock' exists: another git command is writing '.gitshared'; "
        "if none is running, remove '.gitshared.lock'",
    [MSG_ERR_STAGE_GITSHARED] =
        "cannot stage '.gitshared': add it by hand with 'git add .gitshared'",
    [MSG_ERR_PATH_NEWLINE] = "paths with a newline are not supported",
    [MSG_ERR_IS_DIR] = "'%s' is a directory: only single files can be shared",
    [MSG_ERR_NOT_TRACKED] = "'%s' is not tracked by git: add it first",
    [MSG_ERR_CONFLICT] = "'%s' has unresolved conflicts",
    [MSG_ERR_NOT_REGULAR] = "'%s' is not a regular file",
    [MSG_ERR_ALREADY_SHARED] = "'%s' is already shared as '%s'",
    [MSG_ERR_NAME_USED] = "a shared file named '%s' already exists",
    [MSG_ERR_RANDOM] = "cannot generate a random ID",
    [MSG_ERR_PENDING] = "cannot complete a pending operation",
    [MSG_ERR_COMMIT] =
        "commit failed: .gitshared is staged, commit it by hand",
    [MSG_ERR_UPD_COMMIT] =
        "commit failed: %s and .gitshared are staged: commit them together, "
        "or give up with 'git restore -s HEAD -SW -- %s .gitshared'",
    [MSG_ERR_CHAIN] = "cannot update the version chain of '%s'",
    [MSG_ERR_SRC_NOT_REPO] = "'%s' is not inside a git repository",
    [MSG_ERR_SRC_NOT_SHARED] =
        "'%s' is not shared in its repository: run 'git shared set' there",
    [MSG_ERR_SRC_NO_VERSIONS] =
        "cannot get the versions of '%s' from %s: is it committed there?",
    [MSG_ERR_SRC_PENDING] =
        "'%s' is not shared yet in %s: commit .gitshared there, "
        "then run link again",
    [MSG_ERR_SAME_REPO] = "source and destination are the same repository",
    [MSG_ERR_SAME_REPO_UNLINKED] =
        "'%s' is the file of this repository: to link it, give the same file "
        "in a repository that shares it ('git shared status' shows the command)",
    [MSG_ERR_HASH_MISMATCH] =
        "the repositories use different hash algorithms (%s, %s)",
    [MSG_ERR_DEST_PATH] = "invalid destination path: '%s'",
    [MSG_ERR_DEST_EXISTS] = "'%s' already exists",
    [MSG_ERR_ALREADY_LINKED] = "'%s' is already shared here (id %s)",
    [MSG_ERR_PENDING_OP] =
        "'%s' has a pending operation: commit .gitshared first, or restore it",
    [MSG_ERR_UNLINK_UNCOMMITTED] =
        "'%s' is not committed in .gitshared on this branch: commit it first",
    [MSG_ERR_UNLINK_ELSEWHERE] =
        "%s is still shared on branch '%s': run unlink there",
    [MSG_ERR_PRUNE] = "%s: cannot remove peer %s",
    [MSG_ERR_NOT_LINKED] =
        "'%s' is not linked here: run 'git shared link' first "
        "('git shared status' shows the command)",
    [MSG_ERR_INCONSISTENT] =
        "'%s' is inconsistent: 'git shared status' says why and how to fix it",
    [MSG_ERR_BRANCH_RESET_ALONE] =
        "--reset cannot be used with --add, --remove or --default",
    [MSG_ERR_BRANCH_DEFAULT_OP] = "--default needs --add or --remove",
    [MSG_ERR_BRANCH_COMMIT] = "-c and -m can only be used with --default",
    [MSG_ERR_BRANCH_PATTERN] =
        "branch patterns are not supported yet: '%s' (use exact names)",
    [MSG_ERR_BRANCH_NAME] = "invalid branch name: '%s'",
    [MSG_ERR_BRANCH_NOT_IN] = "%s: '%s' is not in the list",
    [MSG_ERR_BRANCH_WRITE] = "%s: cannot change the active branches",
    [MSG_ERR_BRANCH_LAST] =
        "%s: it must stay active on at least one branch "
        "(to stop sharing it: git shared unlink)",
    [MSG_ERR_LANG] = "unknown language: '%s' (use en or it)",
    [MSG_ERR_LANG_WRITE] = "cannot write shared.lang in the global git config",
    [MSG_ERR_RELOCATE_NOTHING] = "no file is linked here: nothing to relocate",
    [MSG_ERR_RELOCATE_WHERE] =
        "this repository does not remember where it was: give <old-path>",
    [MSG_ERR_RELOCATE_SAME] = "this repository is still at %s",
    [MSG_ERR_RELOCATE_EXISTS] =
        "%s still contains a repository: if this one is a copy, "
        "run 'git shared relocate --copy %s'",
    [MSG_ERR_RELOCATE_GONE] =
        "no repository at %s anymore: if this one was moved from there, "
        "run 'git shared relocate %s'",
    [MSG_ERR_RELOCATE_NOT_MOVED] = "%s still contains a repository: it was not moved",
    [MSG_ERR_RELOCATE_NO_PEER] = "no shared file here has %s as a peer",
    [MSG_ERR_RELOCATE_NOT_DIR] =
        "'%s' is not a folder: --peer wants the new path of a moved "
        "repository, not of a file",
    [MSG_ERR_RELOCATE_NOT_REPO] =
        "'%s' is not a git repository: --peer wants the new path of a moved "
        "repository",
    [MSG_ERR_BRANCH_DETACHED] =
        "%s: no default in .gitshared and HEAD is detached: "
        "use --add <branch>",
    [MSG_ERR_RELINK_PATH] =
        "'%s' is declared here at '%s': run link without <destination>",
    [MSG_ERR_RELINK_OPTS] =
        "'%s' is already declared here and is linked as it is: "
        "-f, --merge, --adopt and --to are not used",
    [MSG_ERR_DEST_SHARED] =
        "'%s' is already shared here as '%s', with another ID: "
        "use --adopt to take the ID of the source",
    [MSG_ERR_ADOPT_NOT_SHARED] =
        "'%s' is not shared here: --adopt is not needed",
    [MSG_ERR_FORCE_MERGE] = "-f and --merge cannot be used together",
    [MSG_ERR_NO_RECEIVE_REMOTE] =
        "--no-receive and --remote cannot be used together",
    [MSG_ERR_LINK_NO_BASE] =
        "'%s' already exists and has nothing in common with the shared "
        "file: use --merge to link it and merge them with 'git shared "
        "update', or -f to overwrite it",
    [MSG_ERR_MV_CASE_COMMIT] =
        "'%s' -> '%s' changes only the case, and git cannot commit it alone "
        "here: run 'git shared mv' without -c or -m, then 'git commit'",
    [MSG_ERR_MV_SAME] = "'%s' is already there",
    [MSG_ERR_MV_NO_DIR] = "the folder '%s' does not exist: create it first",
    [MSG_ERR_MV_MERGING] =
        "'%s' has a merge in progress: finish it with 'git shared update', "
        "or give it up with 'git shared update --abort %s'",
    [MSG_ERR_MV_MISSING] =
        "'%s' is not in the index, and '%s' neither: nothing to rename",
    [MSG_ERR_WRITE_FILE] = "cannot write '%s'",
    [MSG_ERR_NOT_SHARED_PATH] = "'%s' is not a shared file",
    [MSG_ERR_LOCAL_CHANGES] =
        "'%s' has local changes: commit or discard them, or use -f",
    [MSG_ERR_PEER_REJECTED] =
        "%s: rejected by %s, which has a newer version: "
        "run 'git shared update'",
    [MSG_ERR_TOO_MANY_PEERS] = "%s: too many peers (at most %u)",
    [MSG_ERR_PUBLISH] = "%s: cannot create the new version",
    [MSG_ERR_MERGE] = "%s: cannot merge",
    [MSG_ERR_CONFLICT_OPEN] =
        "%s: merge conflict: fix it, 'git add' it, then run "
        "'git shared update', or keep one version with "
        "'git shared update --ours' or '--theirs' "
        "(to give up: git shared update --abort '%s')",
    [MSG_ERR_CONFLICT_BINARY] =
        "%s: binary file changed on both sides: the file keeps your "
        "version, see the other one with \"git show ':3:%s'\"; keep one "
        "with 'git shared update --ours' or '--theirs' "
        "(to give up: git shared update --abort '%s')",
    [MSG_ERR_CHOOSE_STAGED] =
        "%s: the conflict is already resolved in the index: run "
        "'git shared update' to finish, or give it up with "
        "'git shared update --abort %s'",
    [MSG_ERR_NO_MERGE] = "%s: no merge in progress",
    [MSG_ERR_NO_MERGE_ANY] = "no merge in progress",
    [MSG_ERR_CHOOSE_NO_MERGE] =
        "%s: no merge in progress: if the versions diverged, run "
        "'git shared update' first, then --ours or --theirs",
    [MSG_ERR_CHOOSE_NO_MERGE_ANY] =
        "no merge in progress: if the versions of a file diverged, run "
        "'git shared update' first, then --ours or --theirs",
    [MSG_ERR_ABORT_OPTS] =
        "--abort cannot be used with -c, -m, -f, --scan or --peers",
    [MSG_ERR_CHOOSE_OPTS] =
        "use only one of --ours and --theirs, without --abort, -f, --scan "
        "or --peers",
    [MSG_ERR_PEERS_OPTS] =
        "--peers cannot be used with -f or with a repository: it starts "
        "from this one",
    [MSG_ERR_TO_OPTS] =
        "--to cannot be used with --peers, --ours, --theirs or --abort",
    [MSG_ERR_LINK_TO_KEPT] =
        "'%s' already exists, and link keeps it as it is: use --to with -f, "
        "or 'git shared update --to' after the commit",
    [MSG_ERR_TO_LINE] = "'%s' is not a '<version> <path>' line",
    [MSG_ERR_TO_TWICE] = "%s: named more than once",
    [MSG_ERR_TO_UNPUBLISHED] =
        "%s: the last commit has changes that are not published: run "
        "'git shared publish' first, or use -f to leave them behind",
    [MSG_ERR_TO_NONE] = "no file was changed",
    [MSG_ERR_CHDIR] = "cannot enter '%s'",
    [MSG_ERR_NO_REMOTE] = "no remote named '%s' in this repository",
    [MSG_ERR_REMOTE_FETCH] =
        "cannot get '%s' from %s: is the file shared there, and can the "
        "repository be reached?",
    [MSG_ERR_NO_CREATOR] =
        "'%s' in %s was never published to a remote: link it with the path "
        "of the file",
    [MSG_ERR_BAD_ID] = "'%s' is not a valid ID",
    [MSG_ERR_CREATOR_PUSH] =
        "%s: cannot push to %s: this repository did not become the creator",
    [MSG_ERR_CREATOR_NEWER] =
        "%s: the %s %s has a newer version: run 'git shared pull'",
    [MSG_ERR_CREATOR_READONLY] =
        "%s: no write access to the %s %s: the version stays only here "
        "(and in your remote). To propose the change, open a pull request "
        "there",
    [MSG_ERR_CREATOR_MISSING] =
        "%s: the %s %s does not have this file: not updated",
    [MSG_ERR_CREATOR_UNREACHABLE] =
        "%s: %s %s not reachable: not updated",
    [MSG_ERR_AUTH_DECIDE_FIRST] =
        "%s: authority change pending on %s: decide first with "
        "'git shared crown --accept %s' or '--reject'",
    [MSG_ERR_PUSH_NO_CREATOR] =
        "%s: no creator yet: run 'git shared push <remote> %s' to choose it",
    [MSG_ERR_PUSH_NOTHING] =
        "no file is shared through a remote: run "
        "'git shared push <remote> <path>' to choose the creator of a file",
    [MSG_ERR_PULL_NO_CREATOR] =
        "%s: no creator, the file is shared only locally: run "
        "'git shared update %s'",

    [MSG_WARN_BAD_ENTRY] = "ignoring invalid entry '%s' in .gitshared",
    [MSG_WARN_NOT_IN_HEAD] =
        "'%s' is not committed yet: the shared file is waiting for it",
    [MSG_WARN_NO_BRANCH] =
        "HEAD is detached: '%s' has no active branch "
        "(add one with: git config --add shared.%s.branch <branch>)",
    [MSG_WARN_DISCARDED] =
        "discarded pending operation on '%s': .gitshared was restored",
    [MSG_WARN_PENDING_NO_BRANCH] =
        "'%s' is waiting for a commit on branch '%s', which no longer "
        "exists (to drop it: git config --remove-section shared.%s)",
    [MSG_WARN_PEER_UNREACHABLE] = "%s: peer %s not reachable",
    [MSG_WARN_PEER_GONE] =
        "%s: peer %s not found: if it was deleted, run 'git shared prune'",
    [MSG_WARN_SUSPENDED] = "%s: suspended on this branch",
    [MSG_WARN_PEERS_UNPUBLISHED] =
        "%s: the peers get the last published version, not your local "
        "change: run 'git shared publish' first",
    [MSG_WARN_HOOK] = "cannot install the hook '%s'",
    [MSG_WARN_HOOK_NOT_SHELL] =
        "%s is not a shell script: left as it is (no git shared warnings "
        "from it: run 'git shared status' after checkout and merge)",
    [MSG_WARN_HOOK_REPAIRED] =
        "%s is not a shell script: removed the git shared block that an "
        "earlier version had added",
    [MSG_WARN_HOOK_PENDING_NOT_SHELL] =
        "%s is not a shell script: left as it is (the pending operation "
        "completes at the next 'git shared' command, not at the commit)",
    [MSG_WARN_MERGE_DROPPED] =
        "%s: the merge in progress was abandoned: dropped",
    [MSG_WARN_PRUNE_KEPT] =
        "%s: peer %s cannot be read now: kept",
    [MSG_WARN_BRANCH_MISSING] = "no branch named '%s' yet",
    [MSG_WARN_MOVED] =
        "this repository was at %s: if it was moved, run 'git shared "
        "relocate'; if it is a copy, 'git shared relocate --copy'",
    [MSG_WARN_BRANCHES_GONE] =
        "%s: none of its active branches exists (%s): "
        "run 'git shared branch %s -a <branch>'",
    [MSG_WARN_RELOCATE_NOT_MEMBER] = "%s: %s does not share this file: skipped",
    [MSG_WARN_AUTH_PENDING] =
        "%s: authority change pending (-> %s): decide first with "
        "'git shared crown --accept %s' or '--reject'",
    [MSG_WARN_COPY_FAILED] = "%s: cannot copy the versions to %s",
    [MSG_WARN_URL_CREDENTIALS] =
        "the URL of remote '%s' contains credentials (a user name or a token):\n"
        "  git shared does not write them in the file history nor show them",
    [MSG_WARN_URL_ARG_CREDENTIALS] =
        "the URL given contains credentials (a user name or a token):\n"
        "  git shared does not write them in the file history nor show them",
    [MSG_WARN_NEW_HEIR] = "%s: new heir in the chain: %s",
    [MSG_WARN_BIRTH_STAGED] =
        "%s: the birth of the file is in .gitshared, staged but not "
        "committed: commit .gitshared, so that whoever clones the "
        "repository can check the chain",
    [MSG_WARN_BIRTH_NOT_WRITTEN] =
        "%s: the birth of the file could not be written to .gitshared: "
        "'git shared status' shows it, from the chain",
    [MSG_PUSH_BIRTH_COMMITTED] =
        "%s: birth written to .gitshared and committed (push the branch "
        "as usual)",
    [MSG_PUSH_BIRTH_COMMIT_MSG] = "Birth of %s",
    [MSG_STATUS_BIRTH_CHANGED] =
        "birth changed in .gitshared: the chain here says %s, .gitshared "
        "%s. The chain wins: restore .gitshared, or it is another file",
    [MSG_STATUS_ALIEN] =
        "version %s from %s is not the same file (another birth): not "
        "taken",
    [MSG_STATUS_BAD_VECTOR] =
        "version %s from %s has an invalid version vector: not taken",
    [MSG_ERR_BAD_VECTOR] =
        "%s: the chain of %s has a version with an invalid version vector: "
        "not taken",
    [MSG_STATUS_DUP_COORD] =
        "version %s from %s repeats version %lu of the writer %s, which here "
        "is another version: a copied repository or a forged version, not "
        "taken",
    [MSG_ERR_DUP_COORD] =
        "%s: the chain of %s repeats version %lu of the writer %s, which here "
        "is another version: a copied repository or a forged version, not "
        "taken",
    [MSG_ERR_LINK_NEED_BIRTH] =
        "%s: give the signed ID <uuid><birth>, as 'git shared status' "
        "shows it in a repository that has the file",
    [MSG_ERR_LINK_BAD_BIRTH] =
        "%s: not a valid signed ID <uuid><birth> (72 hexadecimal digits, "
        "96 with SHA-256, with no separator; the birth is not zero)",
    [MSG_ERR_LINK_BIRTH_DIFFERS] =
        "%s: .gitshared says the birth is %s: a different file with the "
        "same ID",
    [MSG_ERR_LINK_COPY_NO_AUTH] =
        "%s is a copy, and its authority %s does not answer or no longer "
        "has the file: link from the authority, or take the copy as it "
        "is with --from-copy",
    [MSG_WARN_LINK_COPY_EXTRA] =
        "%lu versions of %s are not on the authority: not taken",
    [MSG_VERIFY_MODIFIES] =
        "%s: this change modifies the shared file: it will go to the "
        "authority %s with the next 'git shared publish' and push",
    [MSG_VERIFY_MODIFIES_NOT_AUTH] =
        "%s: this change modifies the shared file: it will go to the "
        "authority %s with the next 'git shared publish' and push, if you "
        "can write there; otherwise propose it there with a pull request",
    [MSG_VERIFY_ID_CHANGED] =
        "%s: the ID in .gitshared changed from %s to %s",
    [MSG_VERIFY_BIRTH_CHANGED] =
        "%s: the birth in .gitshared changed from %s to %s",
    [MSG_VERIFY_BAD_BASE] = "%s: not a commit of this repository",
    [MSG_WARN_BIRTH_CHANGED] =
        "%s: birth changed in .gitshared, from %s to %s: the chain here "
        "wins, see 'git shared status'",
    [MSG_VERIFY_NOT_FAMILY] =
        "%s: the chain at %s is a different file with the same ID (not "
        "the birth in .gitshared)",
    [MSG_ERR_NOT_FAMILY] =
        "%s has a different file with the ID %s (another birth): not "
        "taken",
    [MSG_STATUS_BIRTH_UNCOMMITTED] =
        "the birth of the file is not committed yet: commit .gitshared, "
        "so that whoever clones the repository can check the chain",
    [MSG_WARN_CHAIN_RESTORED] =
        "%s: the version chain was missing: restored from %s",
    [MSG_HOOK_NOT_ALIGNED] = "%s: %s (run 'git shared %s')",
    [MSG_HOOK_ANNOUNCED] =
        "%s: new version announced by a peer (run 'git shared update')",
    [MSG_HOOKS_INSTALLED] = "Hooks installed.",

    [MSG_SET_STAGED] =
        "'%s' is now shared as '%s'. Commit .gitshared to confirm.",
    [MSG_SET_DONE] = "'%s' is now shared as '%s'.",
    [MSG_SET_COMMIT_MSG] = "Share %s",
    [MSG_LINK_STAGED] =
        "'%s' linked as '%s' from %s. Commit it with .gitshared to confirm.",
    [MSG_LINK_DONE] = "'%s' linked as '%s' from %s.",
    [MSG_LINK_COMMIT_MSG] = "Link %s",
    [MSG_LINK_KEPT] =
        "%s: the existing file was kept ('git shared status' shows how it "
        "compares with the shared version)",
    [MSG_LINK_NO_BASE_NEXT] =
        "%s: nothing in common with the shared file: once committed, "
        "'git shared update' merges them (expect conflicts)",
    [MSG_LINK_ADOPTED] =
        "%s: takes the ID of the source; the old ID %s is unlinked by the "
        "same commit",
    [MSG_MV_STAGED] =
        "'%s' renamed to '%s'. Commit it with .gitshared to confirm.",
    [MSG_MV_DONE] = "'%s' renamed to '%s'.",
    [MSG_MV_COMMIT_MSG] = "Rename %s to %s",
    [MSG_UNLINK_STAGED] =
        "'%s' is no longer shared. Commit .gitshared to confirm.",
    [MSG_UNLINK_DONE] = "'%s' is no longer shared: it is now a regular file.",
    [MSG_UNLINK_COMMIT_MSG] = "Unshare %s",
    [MSG_UNLINK_ORPHAN] = "Removed the leftover local data of %s.",
    [MSG_PRUNE_GONE] = "%s: removed peer %s (it no longer exists)",
    [MSG_PRUNE_LEFT] = "%s: removed peer %s (it no longer shares the file)",
    [MSG_PRUNE_REF] = "removed leftover %s",
    [MSG_PRUNE_WOULD_GONE] = "%s: would remove peer %s (it no longer exists)",
    [MSG_PRUNE_WOULD_LEFT] =
        "%s: would remove peer %s (it no longer shares the file)",
    [MSG_PRUNE_WOULD_REF] = "would remove leftover %s",
    [MSG_PRUNE_ONE_WAY] =
        "%s: removed peer %s (it does not list this repository)",
    [MSG_PRUNE_WOULD_ONE_WAY] =
        "%s: would remove peer %s (it does not list this repository)",
    [MSG_PRUNE_NOTICES] =
        "%s: removed the notices of %s (not a peer, and it does not list "
        "this repository)",
    [MSG_PRUNE_WOULD_NOTICES] =
        "%s: would remove the notices of %s (not a peer, and it does not "
        "list this repository)",
    [MSG_PRUNE_NOTHING] = "Nothing to prune.",
    [MSG_BRANCH_FIELD_ACTIVE] = "active",
    [MSG_BRANCH_FIELD_DEFAULT] = "default",
    [MSG_BRANCH_CURRENT] = "current",
    [MSG_BRANCH_MISSING] = "no such branch",
    [MSG_BRANCH_NONE] = "(none)",
    [MSG_BRANCH_NOT_LINKED] = "(not linked here)",
    [MSG_BRANCH_ADDED] = "%s: active on '%s'",
    [MSG_BRANCH_REMOVED] = "%s: no longer active on '%s'",
    [MSG_BRANCH_DEFAULT_ADDED] = "%s: '%s' added to the default",
    [MSG_BRANCH_DEFAULT_REMOVED] = "%s: '%s' removed from the default",
    [MSG_BRANCH_DEFAULT_STAGED] = "Commit .gitshared to confirm.",
    [MSG_BRANCH_RESET] = "%s: active branches reset to the default",
    [MSG_BRANCH_COMMIT_MSG] = "Change the default branches of %s",
    [MSG_RELOCATE_DONE] = "%s: %u of %u peers know the new path",
    [MSG_RELOCATE_COPY] = "%s: shared from here too (%u of %u peers told)",
    [MSG_RELOCATE_PEER] = "%s: peer %s is now %s",
    [MSG_RELOCATE_SELF] = "This repository is now known at %s.",
    [MSG_LANG_CURRENT] = "%s",
    [MSG_LANG_SET] = "Manual language: %s.",
    [MSG_PUB_CREATED] = "%s: new version created",
    [MSG_PUB_NOTIFIED] = "%s: %u of %u peers notified",
    [MSG_PUB_NOTIFIED_SOME] =
        "%s: %u of %u peers notified, %u already had this version",
    [MSG_PUB_UP_TO_DATE] = "%s: already published, every peer has this version",
    [MSG_PUB_NO_PEERS] = "%s: no peers to send it to",
    [MSG_PUB_TO_APPLY] =
        "%s: a newer version exists: run 'git shared update' first",
    [MSG_PUB_DIVERGED] =
        "%s: diverged from the latest version: run 'git shared update'",
    [MSG_PUB_MERGING] =
        "%s: merge in progress: run 'git shared update' first",
    [MSG_PUB_TO_MERGE] =
        "%s: a version from a peer does not follow this one: run "
        "'git shared update' to merge it first",
    [MSG_PUB_NOT_ON_CREATOR] =
        "%s: not on the %s yet: run 'git shared push'",
    [MSG_PUB_COPIED] = "%s: versions copied to %s",
    [MSG_PUSH_CREATOR_NEW] =
        "%s: pushed to %s, which is now the creator of the file",
    [MSG_PUSH_HEIR_NEW] = "%s: %s is now heir %u of %s",
    [MSG_PUSH_HEIR_NOTE] =
        "%s: the %s %s is unreachable; you are heir %u: "
        "'git shared crown %s' to take over",
    [MSG_PULL_HEIR_FOUND] =
        "%s: %s is unreachable; heir %u %s has taken over",
    [MSG_PUSH_TO_CREATOR] = "%s: pushed to the %s %s",
    [MSG_PUSH_NOTHING_NEW] = "%s: nothing new to push (%s %s, last seen %s)",
    [MSG_PUSH_SKIPPED] =
        "no creator, not pushed: %s (to choose one: "
        "git shared push <remote> <path>)",
    [MSG_SKIP_STATE] = "%s: %s, nothing to do",
    [MSG_SKIP_UNLINKED] =
        "%s: %s, skipped: run 'git shared link' first "
        "('git shared status' shows the command)",
    [MSG_SKIP_INCONSISTENT] =
        "%s: %s, skipped: 'git shared status' says why and how to fix it",
    [MSG_UPD_DISCARDED] = "%s: local changes discarded (-f)",
    [MSG_UPD_RECEIVED] = "%s: new version received",
    [MSG_UPD_ABORTED] =
        "%s: merge abandoned, the file is back to the last commit",
    [MSG_UPD_APPLIED] = "%s: new version applied. Commit it to confirm.",
    [MSG_UPD_COMMITTED] = "%s: new version applied and committed.",
    [MSG_UPD_UP_TO_DATE] = "%s: up to date",
    [MSG_UPD_STRANGER] =
        "%s: new version announced by %s, which is not a peer of this "
        "repository. There, 'git shared update --peers' brings it here; "
        "'git shared prune --one-way' stops the notices",
    [MSG_UPD_TO_PUBLISH] =
        "%s: local change not published yet: run 'git shared publish'",
    [MSG_UPD_MERGED] =
        "%s: merged. Commit it to confirm, then run %s.",
    [MSG_UPD_MERGED_COMMITTED] =
        "%s: merged and committed. Run %s to send it.",
    [MSG_UPD_MERGED_PUBLISH] =
        "%s: merged, nothing to commit. Run %s to send it.",
    [MSG_UPD_TO_COMMIT] =
        "%s: the latest version is applied but not committed: commit it "
        "to confirm",
    [MSG_UPD_COMMIT_MSG] = "Update %s",
    [MSG_UPD_PEER_OFF] = "skipped: shared.peerUpdate is false here",
    [MSG_UPD_PEER_BUSY] =
        "skipped: a merge, rebase, cherry-pick or revert is in progress",
    [MSG_UPD_PEER_DETACHED] = "skipped: HEAD is detached",
    [MSG_UPD_PEER_NOTHING] =
        "no longer shares these files: run 'git shared prune'",
    [MSG_UPD_PEER_LOCAL] =
        "%s: skipped, it has local changes: commit or discard them, then "
        "run 'git shared update' there",
    [MSG_UPD_PEER_DIVERGED] =
        "%s: skipped, diverged: run 'git shared update' there to merge",
    [MSG_UPD_PEER_TO_MERGE] =
        "%s: versions still to merge: run 'git shared update' there",
    [MSG_UPD_PEER_MERGING] =
        "%s: skipped, merge in progress: finish it there",
    [MSG_UPD_PEER_SUSPENDED] = "%s: skipped, suspended on this branch",
    [MSG_UPD_PEER_PINNED] =
        "%s: skipped, kept at an older version there with "
        "'git shared update --to'",
    [MSG_UPD_PEER_FAILED] = "cannot run 'git shared update' there",
    [MSG_UPD_PEER_WRITE_FAILED] =
        "%s: cannot apply the new version: run 'git shared update' there",
    [MSG_UPD_PEER_COMMIT_FAILED] =
        "%s: new version applied, the commit failed: commit it there "
        "together with .gitshared",
    [MSG_UPD_PEERS_NONE] = "No local peers to update.",
    [MSG_TO_APPLIED] = "%s: now at version %s. Commit it to confirm.",
    [MSG_TO_COMMITTED] = "%s: now at version %s, committed.",
    [MSG_TO_ALREADY] = "%s: already at version %s",
    [MSG_TO_LATEST] =
        "%s: the latest version is %s: 'git shared update' goes back to it",
    [MSG_TO_COMMIT_MSG] = "Move %s to version %s",

    [MSG_STATUS_NONE] = "No shared files in this repository.",
    [MSG_STATUS_FIELD_PATH] = "path",
    [MSG_STATUS_FIELD_ID] = "id",
    [MSG_STATUS_FIELD_STATE] = "state",
    [MSG_STATUS_UNDECLARED] = "(not declared in .gitshared)",
    [MSG_STATUS_SUSPENDED] = "suspended on this branch (%s)",
    [MSG_STATUS_PENDING_ON] = "%s (on branch %s)",
    [MSG_STATUS_FIELD_NOTE] = "note",
    [MSG_STATUS_FIELD_PEERS] = "peers",
    [MSG_STATUS_FIELD_CREATOR] = "creator",
    [MSG_STATUS_FIELD_AUTHORITY] = "authority",
    [MSG_STATUS_FIELD_HEIRS] = "heirs",
    [MSG_ROLE_CREATOR] = "creator",
    [MSG_ROLE_SOVEREIGN] = "sovereign",
    [MSG_PEER_SAME] = "same version",
    [MSG_PEER_BEHIND] = "older version: run 'git shared publish'",
    [MSG_PEER_NEWER] =
        "newer or different version: run 'git shared update --scan'",
    [MSG_PEER_NO_VERSION] = "no version yet: run 'git shared publish'",
    [MSG_PEER_ANNOUNCED] = "announced, not received yet: nothing to do",
    [MSG_PEER_LEFT] = "no longer shares the file: run 'git shared prune'",
    [MSG_PEER_GONE] = "not found: if it was deleted, run 'git shared prune'",
    [MSG_PEER_UNREACHABLE] = "cannot be read now",
    [MSG_STATUS_ELSEWHERE] =
        "shared on branch '%s', not on this one: nothing to do here",
    [MSG_STATUS_ANNOUNCED] =
        "new version announced by %s, not received: "
        "run 'git shared update'",
    [MSG_STATUS_STRANGER] =
        "new version announced by %s, which is not a peer. There, "
        "'git shared update --peers' brings it here; "
        "'git shared prune --one-way' stops the notices",
    [MSG_STATUS_TO_MERGE] =
        "the version of %s must be merged: run 'git shared update'",
    [MSG_STATUS_CREATOR_UNREACHABLE] =
        "%s %s not reachable: state from the last version seen",
    [MSG_LINK_COPY] = "%s is a copy: the authority of the file is %s",
    [MSG_STATUS_HEIR_FOUND] =
        "%s says the authority is now heir %u %s: to follow it, "
        "'git shared crown %s %s'",
    [MSG_STATUS_HEIR_OTHER] =
        "%s says the authority is now %s, which is not an heir: to follow "
        "it, 'git shared crown %s %s'",
    [MSG_STATUS_CREATOR_BACK] =
        "the creator %s is reachable again: 'git shared crown --restore %s'",
    [MSG_STATUS_HEIRS_EMPTY] =
        "there are no heirs in the chain: choose a sovereign with "
        "'git shared crown <url> %s', or your own remote with "
        "'git shared crown %s'",
    [MSG_STATUS_HEIRS_SILENT] =
        "none of the %u addresses of the line of succession answers: choose "
        "a sovereign with 'git shared crown <url> %s', or your own remote "
        "with 'git shared crown %s'",
    [MSG_STATUS_HEIRS_STILL] =
        "%u of %u addresses of the line of succession answer, none has taken "
        "over: choose a sovereign with 'git shared crown <url> %s', or your "
        "own remote with 'git shared crown %s'",
    [MSG_STATUS_AUTH_NO_FILE] =
        "the %s answers but no longer has the file: if it was removed by "
        "mistake, its maintainers can publish it again",
    [MSG_CREATOR_SAME] = "same version",
    [MSG_CREATOR_AHEAD] = "ahead: run 'git shared push'",
    [MSG_CREATOR_BEHIND] = "newer version on the %s: run 'git shared update'",
    [MSG_CREATOR_DIVERGED] =
        "diverged: run 'git shared update', then 'git shared push'",
    [MSG_CREATOR_DIST_AHEAD] = "%lu %s ",
    [MSG_CREATOR_DIST_BEHIND] = "%lu %s behind, ",
    [MSG_CREATOR_DIST_DIVERGED] = "%lu %s ahead, %lu behind, ",
    [MSG_CREATOR_UNSEEN] = "not checked yet: run 'git shared status --remote'",
    [MSG_CREATOR_MISSING] = "the file is no longer there",
    [MSG_STATUS_CHAIN_MISSING] =
        "the version chain is missing and no copy was found: "
        "run 'git shared unlink %s', then link the file again",
    [MSG_STATUS_MOVED] =
        "renamed to '%s' without git shared: run 'git shared mv %s %s'",
    [MSG_STATUS_GONE] =
        "not in the last commit: if deleted, run 'git shared unlink %s'; "
        "if renamed, 'git shared mv %s <new path>'",
    [MSG_STATUS_ENTRY_REMOVED] =
        "its entry is in the last commit but not in .gitshared: "
        "'git checkout HEAD -- .gitshared' brings it back",
    [MSG_STATUS_ENTRY_ORPHAN] =
        "no branch declares this file any more: "
        "run 'git shared unlink %s'",
    [MSG_CREATOR_SEEN] = "seen %s",
    [MSG_AUTH_CHANGE] = "-> %s, %s (version %s)",
    [MSG_AUTH_BY_PEER] = "crowned by the local peer %s",
    [MSG_AUTH_BY_AUTHORITY] = "moved by the authority itself",
    [MSG_AUTH_BY_UNKNOWN] = "crowned elsewhere",
    [MSG_AUTH_NEW_CREATOR] =
        "the creator changes too, to %s: accept only if you know why",
    [MSG_AUTH_HOW] = "accept with 'git shared crown --accept %s', or '--reject'",
    [MSG_STATUS_RENAMED] =
        "renamed from '%s': commit it with .gitshared to confirm",
    [MSG_STATUS_RENAMED_GONE] =
        "renamed from '%s' in .gitshared, but '%s' does not exist: "
        "restore .gitshared",
    [MSG_STATUS_UNLINKING] =
        "unlinked, no longer shared here: commit .gitshared to confirm, "
        "or restore it to undo",
    [MSG_STATUS_LINK_LOCAL] =
        "declared but not linked in this repository: run 'git shared link %s'",
    [MSG_STATUS_LINK_URL] =
        "declared but not linked in this repository: "
        "run 'git shared link <url> %s%s' with the URL of its creator "
        "or of a copy",
    [MSG_STATUS_LINK_PEER] =
        "declared but not linked in this repository: run 'git shared link "
        "<file>' with the file in a repository that shares it",
    [MSG_STATUS_BASE_UNCOMMITTED] =
        "version %s is the base in .gitshared, not committed: commit "
        ".gitshared with %s if the file has its changes; if you gave up "
        "the update, restore only .gitshared: "
        "'git restore -s HEAD -SW -- .gitshared'",
    [MSG_STATUS_PINNED] =
        "kept at version %s with 'git shared update --to': "
        "'git shared update' goes back to the latest",
    [MSG_STATUS_BASE_RESTORED] =
        "version %s is the base in .gitshared, not committed, and %s is "
        "back as in HEAD: committing .gitshared would make 'publish' undo "
        "that version. Restore it: 'git restore -s HEAD -SW -- .gitshared', "
        "or apply the version again: 'git shared update'",
    [MSG_STATUS_BRANCHES_GONE] =
        "none of its active branches exists (%s): "
        "git shared branch %s -a <branch>",

    [MSG_ERR_CROWN_ARGS] = "crown needs a path, with a remote or URL "
                           "(default: origin), or --restore, --accept or "
                           "--reject",
    [MSG_ERR_HEIRS_EMPTY] =
        "%s: there are no heirs in the chain.\n"
        "  choose a sovereign: 'git shared crown <url> %s',\n"
        "  or your own remote:  'git shared crown %s'",
    [MSG_ERR_HEIRS_SILENT] =
        "%s: none of the %u addresses of the line of succession answers.\n"
        "  choose a sovereign: 'git shared crown <url> %s',\n"
        "  or your own remote:  'git shared crown %s'",
    [MSG_ERR_HEIRS_STILL] =
        "%s: %u of %u addresses of the line of succession answer, none has "
        "taken over.\n"
        "  choose a sovereign: 'git shared crown <url> %s',\n"
        "  or your own remote:  'git shared crown %s'",
    [MSG_ERR_AUTH_NO_FILE] =
        "%s: the %s answers but no longer has the file: if it was removed by "
        "mistake, ask its maintainers to publish it again before choosing "
        "another authority",
    [MSG_ERR_HEIR_FOUND] =
        "%s: the authority is unreachable; %s says it is now heir %u %s: "
        "to follow it, 'git shared crown %s %s'",
    [MSG_STATUS_HEIR_GONE] =
        "version %s removes the heir %s: not taken",
    [MSG_ERR_HEIR_OTHER] =
        "%s: the authority is unreachable; %s says it is now %s, which is "
        "not an heir: to follow it, 'git shared crown %s %s'",
    [MSG_ERR_CREATOR_BACK] =
        "%s: the authority is unreachable, the creator %s is reachable "
        "again: 'git shared crown --restore %s'",
    [MSG_ERR_CROWN_NO_CREATOR] =
        "%s: never published to a remote: there is no authority to move",
    [MSG_ERR_CROWN_MERGING] =
        "%s: merge in progress: finish it with 'git shared update' first",
    [MSG_ERR_CROWN_BAD_URL] =
        "'%s' is neither a remote of this repository nor a usable URL",
    [MSG_ERR_CROWN_BAD_CHAIN] =
        "%s: the latest version at %s is not valid: nothing changed",
    [MSG_ERR_CROWN_OTHER_CREATOR] =
        "%s: %s has this file with another creator (%s): it is not the "
        "same file, nothing changed",
    [MSG_ERR_CROWN_PUSH] =
        "%s: cannot push to %s (no write access, or not reachable): "
        "nothing changed",
    [MSG_ERR_CROWN_RESTORE] =
        "%s: the creator %s cannot be reached or does not have the file: "
        "nothing changed",
    [MSG_ERR_CROWN_NO_TTY] =
        "%s: no terminal to confirm: add --yes to confirm from a script",
    [MSG_ERR_NO_AUTH_CHANGE] = "%s: no authority change to decide",
    [MSG_ERR_AUTH_CHANGE_UNKNOWN] = "%s: no pending authority change to %s",
    [MSG_ERR_AUTH_CHANGES_URL] =
        "%s: %u authority changes pending: say which one, for example "
        "'git shared crown %s %s'",
    [MSG_WARN_CROWN_OLD_NOT_TOLD] = "%s: readers of %s will not be told",
    [MSG_CROWN_ALREADY] = "%s: %s is already the authority: nothing to do",
    [MSG_CROWN_RESTORE_ALREADY] =
        "%s: already follows the creator's line (%s): nothing to do",
    [MSG_CROWN_LAST_SEEN] = "last seen %s",
    [MSG_CROWN_NEVER_SEEN] = "never seen",
    [MSG_CROWN_NOTICE_FROM] = "%s: the authority moves from %s (%s) to %s.",
    [MSG_CROWN_NOTICE_LINE] = "    The creator's line points to %s.",
    [MSG_CROWN_NOTICE_FOLLOW] =
        "    %s already governs the file: it is followed, no write access "
        "needed.",
    [MSG_CROWN_NOTICE_INSTALL] =
        "    %s becomes the sovereign of the file: write access needed.",
    [MSG_CROWN_NOTICE_LOST] =
        "    %s has %lu versions not here: their content will be replaced.",
    [MSG_CROWN_NOTICE_PEERS] = "    %u local peers will have to accept it.",
    [MSG_CROWN_ACCEPT_NOTICE] =
        "%s: the authority moves from %s to %s, %s (version %s).",
    [MSG_CROWN_CONTINUE] = "Continue? [y/N] ",
    [MSG_CROWN_CANCELLED] = "%s: nothing changed",
    [MSG_CROWN_FOLLOWED] = "%s: now follows %s",
    [MSG_CROWN_FOLLOW_AHEAD] =
        "%s: the versions made here are not on %s: 'git shared push' "
        "proposes them",
    [MSG_CROWN_TO_MERGE] =
        "%s: the version of the authority must be merged: run "
        "'git shared update'",
    [MSG_CROWN_INSTALLED] = "%s: pushed to %s, now the sovereign of the file",
    [MSG_CROWN_OLD_TOLD] = "%s: pushed to %s too: its readers will be told",
    [MSG_CROWN_ACCEPTED] = "%s: authority %s accepted",
    [MSG_CROWN_REJECTED] = "%s: authority %s rejected: its versions are ignored",

    [MSG_STATE_ALIGNED] = "aligned",
    [MSG_STATE_TO_APPLY] = "new version to apply",
    [MSG_STATE_TO_PUBLISH] = "to publish",
    [MSG_STATE_DIVERGED] = "diverged",
    [MSG_STATE_TO_COMMIT] = "applied, to commit",
    [MSG_STATE_MERGING] = "merge in progress",
    [MSG_STATE_PENDING] = "pending commit",
    [MSG_STATE_UNLINKED] = "unlinked",
    [MSG_STATE_INCONSISTENT] = "inconsistent",
    [MSG_STATE_ABSENT] = "not declared here",

    [MSG_USAGE_LOG] =
        "usage: git shared log [-n <number>] [--no-receive] [--porcelain] [-z]\n"
        "                      [<path>]\n"
        "\n"
        "Show the versions of a shared file, the latest first.\n"
        "\n"
        "    -n <number>   show only the latest <number> versions\n"
        "    --no-receive  change nothing here: show the chain as it is\n"
        "    --porcelain   stable output for scripts, one line per fact\n"
        "    -z            like --porcelain, each line ending with NUL\n",
    [MSG_ERR_LOG_NONE] = "no shared file here",
    [MSG_ERR_LOG_WHICH] =
        "more than one shared file: say which one, "
        "for example 'git shared %s <path>'",
    [MSG_ERR_LOG_NO_CHAIN] =
        "%s: the version chain is missing: run 'git shared status'",
    [MSG_LOG_LATEST] = "latest",
    [MSG_LOG_AUTHORITY] = "authority",
    [MSG_LOG_HERE] = "this branch",
    [MSG_LOG_HERE_CHANGED] = "this branch, changed",
    [MSG_LOG_FIRST] = "first version",
    [MSG_LOG_MERGE] = "merge",
    [MSG_LOG_SAME] = "same content",
    [MSG_LOG_CREATOR] = "creator %s",
    [MSG_LOG_AUTH] = "authority -> %s",
    [MSG_LOG_HEIRS] = "heirs changed",

    [MSG_WARN_CREATOR_NEWER] =
        "%s: the %s %s has a newer version: run 'git shared pull'",
    [MSG_ERR_LINK_NAME_UNSAFE] =
        "the chain proposes '%s' as the name of the file, which is not a "
        "plain file name: say where to put it, "
        "'git shared link %s %s <path>'",
    [MSG_ERR_PATH_RESERVED] =
        "%s declares the shared files of the repository: it cannot be "
        "shared itself",
    [MSG_ERR_DEST_PARENT_FILE] = "cannot write %s: %s is a file, not a folder",
    [MSG_WARN_PEER_NO_CHAIN] =
        "%s: peer %s does not have this file, or cannot be read",
    [MSG_WARN_PEER_NOT_UPDATED] = "%s: peer %s could not be updated",
    [MSG_ERR_PATH_OUTSIDE] = "'%s' is not a path of this repository",
    [MSG_WARN_PEERS_LEFT_OUT] =
        "%s: %u repositories of the group are not peers of this one: at most "
        "%u peers per file",
    [MSG_WARN_LINK_SOURCE_DIFFERS] =
        "%s is not the latest published version (changes not published or "
        "not committed there): linked the latest version",
    [MSG_WORD_PUBLISH] = "publish",
    [MSG_WORD_UPDATE] = "update",
    [MSG_WORD_RUN_PUBLISH] = "'git shared publish'",
    [MSG_WORD_RUN_PUBLISH_PUSH] = "'git shared publish', then 'git shared push'",
    [MSG_WORD_SHARED_FILES] = "shared files",
    [MSG_PUSH_UNPUBLISHED] =
        "%s: the last commit is not published, so it was not pushed: run "
        "'git shared publish', then 'git shared push'",
    [MSG_PUSH_UNPUBLISHED_DIVERGED] =
        "%s: the last commit is not published, so it was not pushed; the file "
        "diverged from the latest version: run 'git shared update', "
        "'git shared publish', then 'git shared push'",

    [MSG_USAGE_VERIFY] =
        "usage: git shared verify [--strict] [--creator <url>] [--base <rev>]\n"
        "                         [--] [<path>...]\n"
        "\n"
        "Check, for CI, that the shared files of the commit start from the\n"
        "latest version of their authority. Exit code 1 if one does not.\n"
        "\n"
        "    --strict          fail also when a file cannot be checked\n"
        "    --creator <url>   take the version chain from <url>, the creator\n"
        "                      or the current authority, instead of origin\n"
        "    --base <rev>      the base branch of the pull request: the ID\n"
        "                      and the birth in .gitshared must not change\n",
    [MSG_USAGE_LS] =
        "usage: git shared ls [--porcelain] [-z] [--] <url>\n"
        "\n"
        "List the shared files of a remote repository: name, signed ID,\n"
        "creator and authority. <url> can be the name of a remote.\n"
        "\n"
        "    --porcelain       stable output for scripts\n"
        "    -z                like --porcelain, lines end with NUL\n",
    [MSG_ERR_LS_FETCH] =
        "cannot read the shared files of %s: can the repository be reached?",
    [MSG_LS_NONE] = "no shared file at %s",
    [MSG_LS_CREATOR] = "creator %s (authority)",
    [MSG_LS_SOVEREIGN] = "creator %s, authority %s",
    [MSG_LS_COPY] = "creator %s: copy",
    [MSG_LS_COPY_SOVEREIGN] = "creator %s, authority %s: copy",
    [MSG_LS_SKIPPED] =
        "%u chains skipped: not published (no creator) or not valid",
    [MSG_ERR_LINK_NONE_AT] = "no shared file at %s",
    [MSG_ERR_LINK_MANY_AT] =
        "%s has more than one shared file: give its name ('git shared ls "
        "%s' lists them)",
    [MSG_ERR_LINK_NO_NAME] =
        "no shared file named '%s' at %s ('git shared ls %s' lists them)",
    [MSG_ERR_LINK_NOT_AUTH] =
        "%s is not the authority of '%s' (a copy, or a renamed "
        "repository): the chain names %s. Run 'git shared link %s %s'",
    [MSG_ERR_LINK_AMBIGUOUS] =
        "%s has %u shared files named '%s': use the signed ID instead of "
        "the name",
    [MSG_ERR_LINK_NAME_FROM_COPY] =
        "--from-copy needs the signed ID <uuid><birth>, not a name",
    [MSG_LINK_NAMED_AUTH] = "%s: creator %s, authority %s (crowned)",
    [MSG_VERIFY_NONE] = "no shared file here",
    [MSG_VERIFY_NOT_SHARED] = "'%s' is not a file declared in .gitshared",
    [MSG_VERIFY_ALIGNED] = "%s: ok, the latest version",
    [MSG_VERIFY_TO_PUBLISH] =
        "%s: ok, changed on the latest version: publish it after the merge",
    [MSG_VERIFY_AHEAD] =
        "%s: ok, built on the latest version; %s does not have it yet: "
        "run 'git shared push'",
    [MSG_VERIFY_PINNED] =
        "%s: taken back on purpose from version %s to %s, with "
        "'git shared update --to'",
    [MSG_VERIFY_TO_APPLY] =
        "%s: not changed here, but %s has a newer version: "
        "run 'git shared pull'",
    [MSG_VERIFY_DIVERGED] =
        "%s: changed on an old version, not on the latest of %s: run "
        "'git shared pull -c' (it merges), then 'git shared push'",
    [MSG_VERIFY_MISSING] = "%s: declared in .gitshared but not in the commit",
    [MSG_VERIFY_SHALLOW] =
        "%s: the clone is shallow, and the history of the file is needed: "
        "clone with all the history (actions/checkout: fetch-depth: 0)",
    [MSG_VERIFY_LOCAL_ONLY] =
        "%s: shared only between local repositories: not checked",
    [MSG_VERIFY_NO_COPY] =
        "%s: no version chain on %s, so the creator is not known: run "
        "'git shared push' once, or use --creator <url>",
    [MSG_VERIFY_UNREACHABLE] =
        "%s: cannot download the version chain from %s: the version of the "
        "file is not guaranteed to be the latest",
    [MSG_VERIFY_NOT_REMOTE_AT] =
        "%s: the version chain of %s has no creator: not a remote authority "
        "of this file",
    [MSG_VERIFY_AUTH_CHANGED] =
        "%s: checked against %s, the new authority, which replaces %s and is "
        "not accepted here: decide with 'git shared crown --accept' or "
        "'--reject' before 'git shared update'",
    [MSG_USAGE_SIGNERS] =
        "usage: git shared signers [--] <path>\n"
        "   or: git shared signers add [--owner <url>] <public-key> <path>\n"
        "   or: git shared signers ratify <public-key | url> <path>\n"
        "   or: git shared signers remove <public-key | url> <path>\n"
        "\n"
        "Show or change the keys that can sign the versions of a file\n"
        "born with 'git shared push --sign'. <public-key> is an SSH public\n"
        "key (\"ssh-ed25519 AAAA...\") or the path of a .pub file.\n"
        "\n"
        "    add       admit a key (only with a key of the authority)\n"
        "    ratify    accept the key of a new heir\n"
        "    remove    revoke a key; its heir, if any, leaves the line\n"
        "    --owner <url>  the repository of who owns the key\n",
    [MSG_WARN_SIGN_NO_KEY] =
        "%s: no signing key (user.signingKey): the version is not signed, "
        "and whoever gets it from the remote will not take it",
    [MSG_ERR_SIGN_FAILED] =
        "%s: cannot sign the version: check user.signingKey (an SSH key) "
        "and ssh-keygen",
    [MSG_ERR_SIGN_NO_KEY] =
        "%s: no signing key: set user.signingKey to your SSH key, for "
        "example 'git config user.signingKey ~/.ssh/id_ed25519'",
    [MSG_ERR_SIGN_NOT_FIRST] =
        "%s: --sign is chosen once, at the first push: this file already "
        "has a creator",
    [MSG_PUSH_SIGNED] =
        "%s: signed file: from now on every version is signed. First key: %s",
    [MSG_WARN_UNSIGNED] =
        "%s: version %s on %s is not signed by an admitted key: not taken",
    [MSG_STATUS_UNSIGNED] =
        "version %s from %s is not signed by an admitted key: not taken",
    [MSG_AUTH_UNSIGNED] = "; NOT signed by an admitted key",
    [MSG_RATIFY_ASK] = "%s: new heir %s with key %s: ratify? [y/N] ",
    [MSG_WARN_HEIR_PENDING] =
        "%s: %u key(s) waiting to be ratified: see 'git shared signers %s', "
        "then 'git shared signers ratify' or 'git shared signers remove'",
    [MSG_SIGNERS_CHANGED] =
        "%s: signers updated. Run 'git shared push' to send them.",
    [MSG_ERR_KEY_PENDING] =
        "%s: your key is not yet ratified by a signer: nothing sent",
    [MSG_ERR_PUSH_UNSIGNED] =
        "%s: the versions to send are not signed by an admitted key, "
        "nobody would take them: nothing sent. The authority admits a key "
        "with 'git shared signers add'",
    [MSG_ERR_LINK_UNSIGNED] =
        "%s: the versions of %s are not signed by the admitted keys",
    [MSG_ERR_NOT_SIGNED] =
        "%s: the file has no signatures (they are chosen at the first push, "
        "with 'git shared push --sign')",
    [MSG_ERR_NOT_SIGNER] = "%s: your key (user.signingKey) is not a ratified signer",
    [MSG_ERR_SIGNERS_NOT_AUTHORITY] =
        "%s: only a key of the authority in charge can do this",
    [MSG_ERR_SIGNERS_BAD_KEY] =
        "'%s' is not an SSH public key nor a .pub file",
    [MSG_ERR_SIGNERS_BAD_OWNER] = "'%s' is not a usable URL",
    [MSG_ERR_SIGNERS_EXISTS] = "%s: the key is already among the signers",
    [MSG_ERR_SIGNERS_UNKNOWN] = "%s: no signer with key or URL '%s'",
    [MSG_ERR_SIGNERS_LAST] =
        "%s: this is the last key of the authority: admit another one first",
    [MSG_SIGNERS_RATIFIED_ALREADY] = "%s: the key is already ratified",
    [MSG_SIGNERS_NONE] = "%s: no signatures",
    [MSG_CROWN_NOTICE_UNSIGNED] =
        "    This authority change is NOT signed by an admitted key.",
    [MSG_LOG_SIGNERS] = "signers changed",

    [MSG_USAGE_COMPARE] =
        "usage: git shared compare [--porcelain] [-z] [<path>]\n"
        "                          [<version> [<version>]]\n"
        "\n"
        "Compare two versions of a shared file: which one contains the\n"
        "other, what each has more, how much history they share.\n"
        "\n"
        "    <version>     a short name shown by 'git shared log', or\n"
        "                  latest, authority, base. None: base and latest;\n"
        "                  one: that version and latest\n"
        "    --porcelain   stable output for scripts, one line per fact\n"
        "    -z            like --porcelain, each line ending with NUL\n",
    [MSG_ERR_COMPARE_NO_AUTHORITY] =
        "%s: no version seen on the authority yet",
    [MSG_ERR_COMPARE_NO_BASE] =
        "%s: the file has no base on this branch",
    [MSG_ERR_COMPARE_NOT_VERSION] = "'%s' is not a version of %s",
    [MSG_COMPARE_HEAD] = "%s: %s and %s",
    [MSG_COMPARE_SAME] = "  the same version",
    [MSG_COMPARE_FORKED] =
        "  the same coordinates in two different versions: a copied\n"
        "  repository, or a forged version vector",
    [MSG_COMPARE_DIVERGED] = "  diverged",
    [MSG_COMPARE_CONTAINS] = "  %s contains %s",
    [MSG_COMPARE_COMMON] = "  common history: %lu %s, until %s (declared date)",
    [MSG_COMPARE_ONLY] = "  only in %s: %lu %s",
    [MSG_COMPARE_KINSHIP] = "  kinship: %u%%",
    [MSG_COMPARE_UNVERIFIED] =
        "  %s is not in the local chain: its version vector is not verified",
    [MSG_COMPARE_VERSION] = "version",
    [MSG_COMPARE_VERSIONS] = "versions",

    [MSG_USAGE_WAIT] =
        "usage: git shared wait [--timeout <seconds>] [--] [<path>...]\n"
        "\n"
        "Wait until a peer announces a new version of a shared file, say\n"
        "which file and which peer, and exit. Nothing is received: run\n"
        "'git shared update' next. Without <path>, all the shared files.\n"
        "\n"
        "    --timeout <seconds>   stop waiting after that long, with exit\n"
        "                          code 2; 0 looks once and does not wait\n",
    [MSG_ERR_WAIT_SECONDS] = "'%s' is not a number of seconds",
    [MSG_ERR_WAIT_NO_INBOX] =
        "the .git of this repository is a file (a secondary worktree): "
        "the notices of new versions do not reach it, there is nothing to "
        "wait for",
    [MSG_ERR_WAIT_NONE] = "no shared file linked here: nothing to wait for",
    [MSG_WAIT_NEW_FROM] = "%s: new version announced by %s",
    [MSG_WAIT_NEW] = "%s: new version announced",
    [MSG_WAIT_TIMEOUT] = "no new version announced",
    [MSG_WAIT_MUTEX] = "%s: the mutex is yours until %s",

    [MSG_USAGE_LOCK] =
        "usage: git shared lock [--wait [--timeout <seconds>]] [--] <path>...\n"
        "\n"
        "Take the mutex of a shared file among the local repositories that\n"
        "share it, before changing the file. If another repository holds\n"
        "it, this one joins the queue: exit code 2. Run again to renew\n"
        "it; it expires after 10 minutes. Release with 'git shared unlock'.\n"
        "\n"
        "    --wait                wait until the mutex is yours\n"
        "    --timeout <seconds>   with --wait: stop waiting after that long,\n"
        "                          staying in the queue; exit code 2\n",
    [MSG_USAGE_UNLOCK] =
        "usage: git shared unlock [--next <repo>] [--] <path>...\n"
        "\n"
        "Release the mutex of a shared file: it goes to the first\n"
        "repository in the queue. From a repository in the queue, withdraw\n"
        "the request.\n"
        "\n"
        "    --next <repo>   pass the mutex to that repository, a peer of the\n"
        "                    file, ahead of the queue\n",
    [MSG_ERR_MUTEX_NO_VIEW] =
        "the .git of this repository is a file (a secondary worktree): "
        "the mutex cannot be used here",
    [MSG_ERR_MUTEX_DIR] =
        "no folder for the mutexes: shared.mutexDir must be an absolute "
        "path, or the folder of the user must be known",
    [MSG_ERR_MUTEX_WRITE] = "cannot write in the mutex folder '%s'",
    [MSG_ERR_LOCK_TIMEOUT_ALONE] = "--timeout needs --wait",
    [MSG_ERR_LOCK_MISMATCH] =
        "'%s': %s holds the mutex until %s, but the mutex folder of this "
        "repository (%s) does not say so: the two repositories use "
        "different folders, set the same shared.mutexDir in both",
    [MSG_ERR_LOCK_FULL] = "'%s': too many repositories are waiting for the mutex",
    [MSG_LOCK_TAKEN] = "%s: mutex taken, yours until %s",
    [MSG_LOCK_RENEWED] = "%s: mutex renewed, yours until %s",
    [MSG_LOCK_QUEUED_NEXT] =
        "%s: mutex held by %s until %s; this repository is in the queue, "
        "the next to get it",
    [MSG_LOCK_QUEUED] =
        "%s: mutex held by %s until %s; this repository is in the queue, "
        "%lu waiting before it (the holder not counted)",
    [MSG_LOCK_WAITING] = "%s: waiting for the mutex",
    [MSG_LOCK_TAKEN_WAITED] = "%s: mutex taken after %lu s, yours until %s",
    [MSG_LOCK_HINT_WAIT] =
        "Not yours yet: 'git shared lock --wait' waits for the turn, "
        "'git shared unlock' leaves the queue.",
    [MSG_ERR_UNLOCK_NEXT_REPO] = "'%s' is not a repository",
    [MSG_ERR_UNLOCK_NEXT_PEER] = "'%s' is not a peer of '%s'",
    [MSG_ERR_UNLOCK_EXPIRED] =
        "'%s': the mutex of this repository expired at %s: run "
        "'git shared update' and check your changes again",
    [MSG_ERR_UNLOCK_NOT_HELD] = "'%s': this repository does not hold the mutex",
    [MSG_ERR_UNLOCK_NOT_HELD_BY] =
        "'%s': this repository does not hold the mutex: %s holds it",
    [MSG_UNLOCK_RELEASED] = "%s: mutex released",
    [MSG_UNLOCK_PASSED] = "%s: mutex passed to %s",
    [MSG_UNLOCK_WITHDRAWN] = "%s: request withdrawn from the queue",
    [MSG_STATUS_FIELD_MUTEX] = "mutex",
    [MSG_STATUS_MUTEX_MINE] = "yours until %s",
    [MSG_STATUS_MUTEX_PASSED] =
        "passed to this repository, yours until %s (git shared lock %s)",
    [MSG_STATUS_MUTEX_HELD] = "held by %s until %s",
    [MSG_STATUS_MUTEX_QUEUE] = "queue: %s",
    [MSG_STATUS_MUTEX_HERE] = "this repository",
};

_Static_assert(sizeof msg_en / sizeof msg_en[0] == MSG_COUNT,
               "msg_en: one text per message ID");

const char *msg(eMsgId_t id)
{
    const char *s = NULL;

    if ((unsigned)id < (unsigned)MSG_COUNT) {
        s = msg_en[id];
    }
    /* Un buco nella tabella e' un errore di programmazione: lo si rende
     * visibile invece di passare NULL a printf. */
    return (s != NULL) ? s : "(missing message)";
}

static void vreport(const char *prefix, eMsgId_t id, va_list ap)
{
    fputs(prefix, stderr);
    (void)vfprintf(stderr, msg(id), ap);
    fputc('\n', stderr);
}

void msg_fatal(eMsgId_t id, ...)
{
    va_list ap;

    va_start(ap, id);
    vreport("fatal: ", id, ap);
    va_end(ap);
}

void msg_error(eMsgId_t id, ...)
{
    va_list ap;

    va_start(ap, id);
    vreport("error: ", id, ap);
    va_end(ap);
}

void msg_warning(eMsgId_t id, ...)
{
    va_list ap;

    va_start(ap, id);
    vreport("warning: ", id, ap);
    va_end(ap);
}
