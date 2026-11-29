# markterm

A terminal that stays faithful to VT/xterm behaviour but understands **one new
escape code**: a private OSC sequence that registers a `<mark>` element — a line
of text that scrolls across the row and wraps back to the start when it reaches
the end. Scrollback (`Shift+PgUp`/`PgDn`) and normal terminal semantics are
preserved; everything else is standard.

The PTY backend is `terminal_interceptor` (git submodule); markterm only adds
the screen model, the marquee element and the renderer.

## Build / test

```sh
git submodule update --init --recursive
make          # builds the backend first
make test     # VT unit tests + PTY end-to-end smoke test
./markterm    # wraps $SHELL (or ./markterm cmd args)
./markterm --version
```

## The new escape code

```
ESC ] 9901 ; <text> BEL     register a <mark> on the current row
ESC ] 9902 BEL              clear all marks
```

For example:

```sh
printf '\033]9901;Hola markterm\007'
```

The text advances one cell every 50 ms and reappears at the left edge after
leaving the right edge. Marks are rendered with bold+underline; the underlying
terminal cells are untouched, so normal output and scrollback still work.

## License

GPLv3.
