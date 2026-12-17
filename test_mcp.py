#!/usr/bin/env python3
"""Protocol level tests for cat2-mcp. Every response line must be valid UTF-8
JSON; a decoder that emits raw EBCDIC breaks this."""

import json
import os
import subprocess
import sys
import tempfile

SERVER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cat2-mcp")
failures = []


def check(cond, what):
    if not cond:
        failures.append(what)
        print("FAIL:", what)


def run(reqs):
    proc = subprocess.Popen([SERVER], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    payload = "".join(json.dumps(r) + "\n" for r in reqs).encode()
    out, _ = proc.communicate(payload)
    lines = out.splitlines()
    replies = []
    for line in lines:
        try:
            replies.append(json.loads(line.decode("utf-8")))
        except Exception as exc:
            check(False, "response is not valid UTF-8 JSON: %s (%r)" % (exc, line[:80]))
            replies.append({})
    return replies


def call(rid, name, arguments):
    return {
        "jsonrpc": "2.0",
        "id": rid,
        "method": "tools/call",
        "params": {"name": name, "arguments": arguments},
    }


def text_of(reply):
    return reply["result"]["content"][0]["text"]


def main():
    tmp = tempfile.mkdtemp(prefix="cat2-mcp-")
    empty = os.path.join(tmp, "empty.txt")
    ascii_txt = os.path.join(tmp, "ascii.txt")
    # "ABC<cent>DEF\n" in IBM-1047
    ebcdic = os.path.join(tmp, "ebcdic.bin")
    invalid_utf8 = os.path.join(tmp, "invalid-utf8.bin")

    open(empty, "wb").close()
    with open(ascii_txt, "wb") as f:
        f.write(b"plain ascii line\nsecond line\n")
    with open(ebcdic, "wb") as f:
        f.write(bytes([0xC1, 0xC2, 0xC3, 0x4A, 0xC4, 0xC5, 0xC6, 0x15]))
    with open(invalid_utf8, "wb") as f:
        f.write(b"caf\xc3\xa9 \xed\xa0\x80\n")

    replies = run([
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        call(3, "cat2_convert", {"text": "caf\u00e9 \u4f60\u597d \u0024"}),
        call(4, "cat2_convert", {"text": "C8 85 93 93 96 15", "input_format": "hex"}),
        call(5, "cat2_convert", {"text": "c8:85:93:93:96:15", "input_format": "hex"}),
        call(6, "cat2_convert", {"text": "hello", "target": "ebcdic"}),
        call(7, "cat2_convert", {"text": "hello", "target": "ebcdic", "output_format": "hex"}),
        call(8, "cat2_read", {"path": empty}),
        call(9, "cat2_read", {"path": ascii_txt}),
        call(10, "cat2_read", {"path": ebcdic}),
        call(11, "cat2_read", {"path": ascii_txt, "max_bytes": 5}),
        call(12, "cat2_detect", {"path": ebcdic}),
        call(15, "cat2_convert", {"text": "48656c6c6f", "input_format": "hex", "target": "ebcdic"}),
        call(16, "cat2_convert", {"text": "hello", "input_format": "hex"}),
        call(17, "cat2_convert", {"text": "c3a9eda080", "input_format": "hex"}),
        call(18, "cat2_read", {"path": invalid_utf8}),
        call(19, "cat2_convert", {"text": "caf\u00e9 \ud800"}),
        call(20, "cat2_convert", {"text": "f4908080", "input_format": "hex"}),
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call",
         "params": {"name": "cat2_nope", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 14, "method": "resources/list", "params": {}},
    ])

    check(len(replies) == 20, "expected 20 replies, got %d" % len(replies))
    by_id = {r.get("id"): r for r in replies if r}

    check(by_id.get(1, {}).get("result", {}).get("serverInfo", {}).get("name") == "cat2-mcp",
          "initialize returns server identity")
    tools = [t["name"] for t in by_id.get(2, {}).get("result", {}).get("tools", [])]
    check(tools == ["cat2_read", "cat2_detect", "cat2_convert", "cat2_help"],
          "tools/list lists the four tools: %r" % (tools,))

    check(text_of(by_id[3]) == "caf\u00e9 \u4f60\u597d $", "\\uXXXX escapes are decoded")
    check(text_of(by_id[4]) == "Hello\n", "hex input decodes EBCDIC")
    check(text_of(by_id[5]) == "Hello\n", "colon separated hex input decodes EBCDIC")
    check(text_of(by_id[6]).startswith("hex ("), "EBCDIC output falls back to hex")
    check("88 85 93 93 96" in text_of(by_id[6]), "EBCDIC bytes of hello are correct")
    check("88 85 93 93 96" in text_of(by_id[7]), "output_format=hex honours the request")
    check(by_id[8]["result"].get("isError") is None, "empty file is not an error")
    check("0 bytes read" in text_of(by_id[8]), "empty file reports zero bytes")
    check("plain ascii line" in text_of(by_id[9]), "ASCII file decodes")
    check("ABC.DEF" in text_of(by_id[10]), "EBCDIC file keeps one table per line")
    check("[truncated" in text_of(by_id[11]), "max_bytes truncates")
    check(text_of(by_id[11]).endswith("plain"), "max_bytes limits the read")
    check("IBM-1047" in text_of(by_id[12]), "detect names the codepage")
    check(by_id[13].get("error", {}).get("code") == -32601, "unknown tool is an error")
    check(by_id[14].get("error", {}).get("code") == -32601, "unknown method is an error")
    check(text_of(by_id[15]).startswith("hex (5 bytes)"), "ASCII to EBCDIC is hex")
    check(text_of(by_id[16]).startswith("Error") or "isError" in by_id[16]["result"],
          "odd hex input is rejected")
    check(text_of(by_id[17]) == "\u00e9...", "surrogate UTF-8 bytes are replaced")
    check("caf\u00e9 ..." in text_of(by_id[18]), "cat2_read returns valid UTF-8")
    check(text_of(by_id[19]) == "caf\u00e9 \ufffd", "unpaired surrogate escape is replaced")
    check(by_id[20].get("result", {}).get("isError") is None,
          "out-of-range UTF-8 is handled without a protocol error")

    for name in ("empty.txt", "ascii.txt", "ebcdic.bin", "invalid-utf8.bin"):
        os.unlink(os.path.join(tmp, name))
    os.rmdir(tmp)

    if failures:
        print("%d cat2-mcp test(s) FAILED" % len(failures))
        return 1
    print("All cat2-mcp tests passed!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
