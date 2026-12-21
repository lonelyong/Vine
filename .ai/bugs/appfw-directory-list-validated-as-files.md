# UserIO: a directory list validated every entry as a file

- **Status**: Fixed (2026-12-21); regression cases cover both directions (a directory accepted, a file refused as "not a directory").
- **Found**: 2026-12-21, during the ConsolePanel / UserIO structure refactor.
- **Module**: `src/fw/appfw`
- **Files**: `src/UserIO.cpp` (`checkPathLine(DirectoryReadOptions)`), `tests/test_gui/test_gui.cpp` (`UserIOTest.PathCheckTable`, `ConsoleUserIOReadTest.DirReadRejectsAFileAndAcceptsADirectory`)

## Symptom and impact

A read that asked for several directories checked each entry against the file rule: a directory in the list was refused
with "%1 is not a file" and a file was accepted. Both backends call the same `checkPathLine(text, DirectoryReadOptions)`
overload, so `askDirectoriesAsync()` accepted files and refused directories while `askDirectoryAsync()` behaved
correctly.

## Root cause

`checkPathLine(const String&, const DirectoryReadOptions&)` built a `FileReadOptions` from the common fields and called
the file-list overload; that overload then called the file `checkPath(text, options)`, which applies the file rule
(`directory = false`). The single-directory path passed its directory flag to a private helper, but the list path lost
the kind by converting the options instead of carrying it.

## Fix

`UserIO.cpp` maps both option types onto one internal `PathRule` (directory flag, `require_existing`, extensions) and
runs `checkOnePath()` / `checkPathList()` on it. Both list overloads pass their own directory flag, so a directory list
checks every entry as a directory and the file list checks every entry as a file. The private three-parameter
`checkPath()` is gone.

## Verification

- `UserIOTest.PathCheckTable` checks a directory list accepts two directories and refuses a file with "不是目录".
- `ConsoleUserIOReadTest.DirReadRejectsAFileAndAcceptsADirectory` verifies `askDirectoriesAsync()` on the stdin host
  accepts a `;`-separated directory pair and prints "不是目录" when given a file.

## Design constraints

The finding touches **G1** (one rule per kind - a directory question must not be answered by the file rule) and **G6**
(both backends report the same words for the same refusal).
