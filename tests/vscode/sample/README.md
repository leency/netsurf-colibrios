# VS Code on ColibriOS

This is the **Monaco editor** — the editor that powers Visual Studio Code —
running inside NetSurf on ColibriOS.

## What works

- Syntax highlighting for ~80 languages (`vs/basic-languages`)
- IntelliSense for JavaScript / TypeScript, JSON, CSS, HTML
- Find / Replace (`Ctrl+F`, `Ctrl+H`), multi-cursor (`Ctrl+D`, `Alt+Click`)
- Command Palette (`F1`)
- Real files through the `__nsFs*` bridge: open, edit, `Ctrl+S`

## Try

1. Click `hello.c` in the explorer.
2. Type something, press `Ctrl+S`.
3. Reopen the file — the change is on disk.

> Workers run on the main thread here: a long IntelliSense pass pauses the UI.
