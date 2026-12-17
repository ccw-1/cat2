# cat2, Intelligent Auto-Detecting Codepage Converter & Terminal Viewer

`cat2` is a stream and file processor for cross-platform z/OS and Unix work. It
detects and converts mixed ASCII, EBCDIC (IBM-1047), UTF-8 and double-converted
text into clean, readable terminal output.

## Features

- Multi-candidate sliding window: ASCII, IBM-1047 EBCDIC, UTF-8, double-converted
  ASCII (`a2e` twice) and double-converted EBCDIC (`e2a` twice), plus a binary
  fallback.
- UTF-8 aware, including sequences split by the window edge.
- Character quality scoring breaks ties: alphanumeric beats whitespace beats
  punctuation, and control bytes end a candidate's readable prefix.
- Line at a time: once a codepage is chosen for a line, the whole line keeps it,
  so one odd byte cannot flip the rest of the line to another table.
- Byte replacement: a byte the chosen codepage cannot represent becomes `.` and
  the line continues. ANSI escape sequences pass through unchanged.
- Output in ASCII (`-a`, the default) or EBCDIC (`-e`).
- Reads standard input or any number of files, with `-` for stdin.
- Built-in Model Context Protocol server, `cat2-mcp`.

## Building

```bash
cd cat2
make
make test          # unit tests, then the cat2-mcp protocol tests
make install       # to $(PREFIX)/bin, default ~/local
```

`make test` runs `test_runner` and then `test_mcp.py` when `python3` is
available.

## Version

`cat2` version `2.1.0`. Run `cat2 --version` to print it.

## CLI usage

```bash
# View a file with automatic encoding detection
cat2 /path/to/logfile

# Pipe mixed remote logs to cat2
ssh user@zos 'cat /path/to/build.log' | cat2

# Force ASCII output
cat2 -a build.log

# Force EBCDIC output, for example when redirecting on z/OS
cat2 -e build.log

# Report the encoding breakdown instead of the text
cat2 -d build.log

# Send output to standard error and keep the raw input
cat2 -2 -o raw.bin mixed_input.txt
```

Options:

| Flag | Meaning |
|---|---|
| `-a` | ASCII output (default) |
| `-e` | EBCDIC (IBM-1047) output |
| `-2` | Write converted output to file descriptor 2 |
| `-d`, `--detect` | Print the encoding breakdown instead of the text |
| `-o <file>` | Append the raw, unconverted input to `<file>` |
| `-h`, `--help` | Usage |
| `-v`, `--version` | Version |

## What the output guarantees

- The converted stream contains no NUL bytes and no C0 controls other than tab,
  newline, carriage return and ESC.
- Bytes the detected codepage cannot show become `.`. They do not end the line
  and they do not change the codepage for the rest of the line.
- Accented and national characters that have no ASCII form show as `.`. cat2
  prints ASCII, not Latin-1 or UTF-8, for converted EBCDIC text.

## MCP server

`cat2-mcp` runs over stdio as newline-delimited JSON-RPC 2.0.

Tools:

- `cat2_read` (`path`, `max_bytes`): read and auto-decode a file. The default
  limit is 65536 bytes, the maximum is 16777216. The header reports how many
  bytes were read and whether the file was truncated.
- `cat2_detect` (`path`): report the encoding distribution.
- `cat2_convert` (`text`, `target`, `input_format`, `output_format`): convert
  in-memory input. `input_format` is `text` (default) or `hex`, so raw EBCDIC
  bytes can be supplied as `C88593939615` or `C8 85 93 93 96 15`. `target` is
  `ascii` (default) or `ebcdic`. Results that are not valid UTF-8, such as
  EBCDIC output, come back as hex.
- `cat2_help`: usage summary.

Register it in `.bob/mcp.json`:

```json
{
  "mcpServers": {
    "cat2": {
      "command": "/path/to/cat2/cat2-mcp",
      "args": []
    }
  }
}
```

## Known limits

- Detection works on the first line of each window. A wrong guess on an
  ambiguous short final line is possible when several codepages decode it into
  plausible letters.
- Latin-1 input is not a candidate; its high bytes show as `.` unless the file
  is also valid UTF-8.
- Lines longer than the 4096 byte window keep the codepage chosen at the start
  of the line, but the first choice is made from the first window only.

## License

MIT, see [LICENSE](LICENSE).
