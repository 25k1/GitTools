# gittools

A small helper that replaces the parts of TortoiseGit I actually used:
see what a `git pull` brought in, browse a branch's log, switch branches, read diffs, commit, stash and rebase. Just a few keyboard-friendly windows behind short git aliases.

## Why

TortoiseGit's shell extension started hanging and crashing Explorer on my machine, and I only ever used a few things from it. So gittools is those things and little else.

## Features

- **`git pl`** - runs `git pull` with its output streaming to your terminal, then opens the log dialog if commits arrived. Silent when already up to date.
- **`git lg`** - log dialog for any `git log` arguments (rev range, `--all`, `-n`, paths).
- **`git br`** - branch and tag window with current marker, type, upstream, ahead/behind and tip subject. `Ctrl+1`/`2`/`3` show all, branches or tags; `Ctrl+N` new branch, `Ctrl+T` new tag, `Del` delete, `Ctrl+L` log, `Ctrl+R` rebase the current branch onto the selection.
- **`git ci`** - commit window: message, Amend, Sign off, and a checklist of changed files (checked files are committed). `Ctrl+Enter` commits, `Ctrl+Shift+Enter` commits and pushes. Files can be diffed, discarded (new files go to the trash) or ignored.
- **`git rb [upstream]`** - interactive rebase window: pick, reword, edit, squash, fixup or drop (`Ctrl+Shift+P/R/E/S/F/D`), move commits with `Alt+Up/Down`, edit reword and squash messages in place, then `Ctrl+Enter`. With letter navigation off (View menu), plain `P`, `R`, `E`, `S`, `F` and `D` set the action. Conflicts open the conflict window (Continue `Ctrl+Enter`, Skip, Abort, Mark resolved `Space`).
- **Log dialog** - commit list, message, and changed files with insertion and deletion counts. The changed files menu opens or copies a file's location or edits it. Find (`Ctrl+F`, `F3`), Go to commit (`Ctrl+G`), Filter by message, author and date (`Ctrl+D`, `Ctrl+Shift+D` clears).
  - **Working tree and stashes** - when the log includes HEAD, local changes and stashes are listed above the commits. Stage (`Ctrl+S`), unstage (`Ctrl+U`), toggle (`Space`), discard (`Del`), ignore, commit (`Ctrl+K`), stash all or selected files, and apply, pop or drop stashes.
  - **Rewrite** - Rebase menu: rebase interactively from here (`Ctrl+R`), reword (`Ctrl+Shift+R`), squash into previous (`Ctrl+Shift+S`), fix up with staged changes (`Ctrl+Shift+F`), drop (`Ctrl+Shift+Del`); Edit > Undo last rewrite (`Ctrl+Z`) takes it back.
- **Diff viewer** - select one or more files to read their diffs together. Find with `Ctrl+F`. `Ctrl+E` opens the file in your editor, and `Ctrl+Shift+E` opens it at the matching line of the real file. Added and removed lines play a sound as you arrow through them, and `Ctrl+I` hides the `+`/`-` markers while keeping the sounds; `Ctrl+Shift+C` still copies with markers. Long lines can be wrapped at a set width; the wrapped part of a line starts with its marker and `> ` (copying gives the original line). `H`, `F` and `C` jump to the next hunk, file or change (`Shift` for previous), `Ctrl+G` goes to a line. Every command is also in the menu bar and the context menu.
- **`git diff`** - optionally opens in gittools instead of the terminal pager (`gittools install-diff`, or File > Options): a list of the changed files with File and Edit menus, where `Enter` opens the selected files in the diff viewer (`Ctrl+A` selects all).
- **Git's editor** - `gittools install-editor` makes gittools git's editor: commit, merge and tag messages open in a message dialog, `git rebase -i` opens the rebase window, and anything else goes to your previous editor.
- **`git pr`** - pull request window for GitHub and Gitea: open, closed or all pull requests (`Ctrl+1`/`2`/`3`), the conversation (`H` and `Shift+H` move between entries) and the changed files (`Enter` shows the diff). Check out (`Ctrl+O`), create (`Ctrl+N`), comment (`Ctrl+M`), merge (`Ctrl+Shift+M`), close or reopen. Signing in takes an access token, or reuses a `gh` or `tea` login; File > Switch account picks another account for the repository. After `Commit and push` the commit window offers to create a pull request when the branch has none.
- **Reviews** - in a pull request's diff, review threads appear indented after their line, with a short sound when the caret reaches one; `T` and `Shift+T` move between threads. The Review menu comments on the current line (`Ctrl+M`) or suggests a change to it (`Ctrl+Shift+M`), replies (`Ctrl+R`), resolves threads (GitHub), and applies a suggestion to the working tree when the lines still match the pull request. Comments can be kept as drafts, saved in the repository's git directory, and sent together with Comment, Approve or Request changes (`Ctrl+Shift+R`, also in the pull request window).
- **`git is [NUMBER | new]`** - issue window for GitHub, Gitea or Redmine: open, closed or all issues (`Ctrl+1`/`2`/`3`) and the conversation. Create (`Ctrl+N`), comment (`Ctrl+M`), edit labels, assignees and milestone (`Ctrl+E`), close or reopen, and create a branch for the issue (`Ctrl+B`, named like `42-crash-on-start` and started from the remote default branch).
- **Redmine** - File > Link Redmine project in the issue window stores the server and project in the repository's own config, and File then switches between Redmine and GitHub or Gitea issues. Signing in takes the API key from My account, or a user name and password once to fetch it. Redmine issues show their status, tracker, priority and target version; `Ctrl+E` edits the status, assignee, version, done ratio and custom fields, and `Ctrl+T` logs time. The `#` picker inserts `refs #12` or `fixes #12` as chosen, and after `Commit and push` the commit window offers to add a note listing the pushed commits, and optionally a new status, to the issues they mention.
- **References** - in the log's message pane and in pull request and issue conversations, `Enter` on `#123`, `owner/repo#123` or an issue or pull request link opens it in gittools, and `Shift+Enter` opens it in the browser. In the commit window, typing `#` at the start of a word (or `Ctrl+I`) offers the open issues and pull requests to insert, as `#12`, `refs #12` or `fixes #12`.
- **`git ck [REVISION]`** - CI checks of a commit (default `HEAD`) on GitHub or Gitea, failures first. The log pane shows the job log without timestamps or colour codes; `F8` and `Shift+F8` move between error lines, `Ctrl+F8` and `Ctrl+Shift+F8` between steps. Re-run failed jobs (`Ctrl+R`), re-run all (`Ctrl+Shift+R`), re-run one job or cancel a run (GitHub Actions). The window refreshes while checks run and plays a sound and announces the result when they finish; moving through the list plays a short sound for passed, failed and running checks. `Ctrl+Shift+K` opens it from the log, branch and pull request windows, which also have a Checks column (hidden in the log by default).
- **GitHub and Gitea** - `Ctrl+Shift+B` opens the selected commit (log), the file at the current line (diff viewer) or a branch compared with the default branch (branch window) in your browser; `Ctrl+Shift+P` in the branch window opens a new pull request page. Self-hosted Gitea servers are recognised automatically.
- **Status bar** - shows the running git command and whether it succeeded, failed or was cancelled.

## Build

### Windows

Requires Visual Studio (tested on 2022 and 2026) with the C++ Clang tools, CMake and Ninja.

```
build.bat
```

### Linux

Requires CMake 3.25+, GCC 13+ or Clang 19+, pkg-config and the GTK 3, zlib and libcurl development packages (configure with `-DGITTOOLS_FORGE=OFF` to build without libcurl and the GitHub and Gitea features). On Debian or Ubuntu:

```
sudo apt install build-essential cmake ninja-build pkg-config libgtk-3-dev zlib1g-dev libcurl4-openssl-dev
./build.sh
```

To stamp a version into the binary (`--version`, and the file properties on Windows):

```
build.bat Release clean -DGITTOOLS_VERSION=1.2.3
./build.sh Release clean -DGITTOOLS_VERSION=1.2.3
```

Add `test` to also build and run the unit tests (`build.bat test`, `./build.sh test`), or `tests` to build and run only them. Both scripts use the presets in `CMakePresets.json`, which IDEs pick up too.

## Install

Download the binary from the
[releases page](https://github.com/25k1/GitTools/releases/latest), or build it
yourself as above: `gittools.exe` on Windows, `gittools-linux-x86_64` on Linux
(rename it to `gittools`, `chmod +x` it and put it on your `PATH`, for example
`~/.local/bin`; it needs GTK 3 and a glibc at least as new as Ubuntu 26.04). Put it somewhere stable, then:

```
gittools install-alias
```

That registers `git pl`, `git lg`, `git br`, `git ci`, `git rb`, `git pr`, `git is` and `git ck` in your global git config, pointing at the exe by full path. Re-run it if you move the binary;
`gittools uninstall-alias` removes them.

## Subcommands

| Command | What it does |
| --- | --- |
| `gittools pull-log [args]` | `git pull` + post-pull log dialog |
| `gittools log [args]` | log dialog for any `git log` args |
| `gittools log-range OLD NEW` | log dialog for `OLD..NEW` |
| `gittools branch` | branch and tag window |
| `gittools commit` | commit window |
| `gittools pr` | pull request window |
| `gittools issues [NUMBER \| new]` | issue window, optionally at an issue or with a new one |
| `gittools checks [REVISION]` | ci checks window |
| `gittools rebase [UPSTREAM]` | interactive rebase onto UPSTREAM (default: the upstream branch), or the conflict window when a rebase or merge is in progress |
| `gittools install-alias` / `uninstall-alias` | add or remove the aliases |
| `gittools install-diff` / `uninstall-diff` | make `git diff` open in the diff viewer, or undo it |
| `gittools install-editor` / `uninstall-editor` | use gittools as git's editor, or restore the previous one |
| `gittools diff-view` | diff viewer for a diff on standard input, e.g. `git diff \| gittools diff-view` |
| `gittools --version`, `-v` | print the version |

## Configuration

Settings live in your global git config under `gittools`. File > Options and the Find dialog write them for you, or set them by hand:

| Key | Default | Meaning |
| --- | --- | --- |
| `gittools.editor` | auto-detect | Editor command. `%1` is the file path (appended if absent), `%L` the line number. On Windows Notepad++ is found automatically and gets `-n<line>`; on Linux common editors (VS Code, Sublime, gedit, Kate, vim, emacs and others) get the line number automatically, and without a setting `xdg-open` is used |
| `gittools.soundvolume` | `50` | Diff line sound volume, 0-100; `0` silences them |
| `gittools.audiodevice` | default device | Output device id for the diff line sounds (WASAPI on Windows, PulseAudio or ALSA on Linux) |
| `gittools.diffmarkers` | `true` | Show the `+`/`-` markers in the diff viewer; `Ctrl+I` there toggles it |
| `gittools.linewrap` | `0` | Wrap diff viewer lines at this many characters; `0` turns wrapping off |
| `gittools.debounce` | `250` | Milliseconds to wait after moving through commits before loading the selected commit's details; `0` loads immediately and takes the commit list's insertions/deletions from `git log --shortstat`, so they are there as soon as a row gets focus (may be slow on network drives) |
| `gittools.unloadfarcommits` | `false` | Drop commits far from view in huge logs and reload them from git when needed |
| `gittools.commitcolumns` | `subject,author,date,insertions,deletions,-checks` | Column order of the commit list; a `-` prefix hides a column. Options > Configure columns edits it |
| `gittools.changecolumns` | `name,state,insertions,deletions` | Same for the changed files list |
| `gittools.branchcolumns` | `name,state,type,upstream,tracking,checks,subject` | Same for the branch list |
| `gittools.todocolumns` | `action,subject,hash` | Same for the rebase list |
| `gittools.statswait` | `1000` | With `debounce` 0, milliseconds to wait for line counts before showing a row without them |
| `gittools.wraparound` | `false` | Whether find and diff navigation wrap past the end |
| `gittools.matchcase` | `false` | Whether find matches case |
| `gittools.branchfilter` | `branches` | Branch window filter: `all`, `branches` or `tags` |
| `gittools.switchnewbranch` | `true` | Switch to a newly created branch |
| `gittools.signoff` | `false` | Add a Signed-off-by line in the commit window |
| `gittools.letternav` | `true` | In the rebase list, letters move between rows; when `false`, `P`, `R`, `E`, `S`, `F` and `D` set the action |
| `gittools.rebaseautosquash`, `rebaseautostash`, `rebaseupdaterefs`, `rebasekeepbase` | `false` | Rebase window options, remembered between runs |
| `gittools.<host>.forge` | auto-detect | `github` or `gitea` for a server, e.g. `gittools.git.example.com.forge`; detected and saved on first use |
| `gittools.<host>.token` | none | API token for a server when git's credential helper has none; `GH_TOKEN`/`GITHUB_TOKEN`, `GITEA_TOKEN` and `REDMINE_API_KEY` also work |
| `gittools.<host>.accounts` | none | Comma-separated account names on a server; the first is the default, and `gittools.<host>.account` in a repository's own config picks another |
| `gittools.pullcolumns` | `state,checks,number,title,author,branch,updated,comments` | Columns of the pull request list |
| `gittools.issuecolumns` | `state,number,title,author,labels,assignees,milestone,updated,comments` | Columns of the issue list |
| `gittools.issuefilter` | `open` | Issues shown: `open`, `closed` or `all` |
| `gittools.issuecomplete` | `true` | Offer issues and pull requests when `#` is typed in the commit message |
| `gittools.issuekeyword`, `redminekeyword` | `none`, `refs` | How the picker inserts a GitHub or Gitea and a Redmine reference: `none`, `refs` or `fixes` |
| `gittools.redmine.url`, `gittools.redmine.project` | none | Redmine server and project identifier, in a repository's own config |
| `gittools.issues` | auto | `redmine` or `forge`: where a repository's issues come from; Redmine when a project is linked |
| `gittools.redmine.pushnote` | `true` | Offer to note pushed commits on the Redmine issues they mention |
| `gittools.checkcolumns` | `state,name,summary,duration,started` | Columns of the checks list |
| `gittools.pullfilter` | `open` | Pull requests shown: `open`, `closed` or `all` |
| `gittools.mergemethod`, `mergedeleteremote`, `mergedeletelocal` | `merge`, `true`, `true` | Merge dialog choices, remembered between merges |
| `gittools.reviewdraft` | `true` | Keep new line comments as review drafts instead of sending them at once |
| `gittools.dateformat` | `relative` | Dates in pull request windows: `relative` ("3 days ago") or `absolute` |
| `gittools.debug` | `false` | Show the Output pane with the full git transcript |

Quote the editor path only if it contains spaces:

```
git config --global gittools.editor "\"C:/Program Files/Notepad++/notepad++.exe\" -n%L"
```

## Donate

If you find this useful: you can buy me a cup of bear at <https://paypal.me/gozaltech>
