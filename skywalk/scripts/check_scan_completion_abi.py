#!/usr/bin/env python3
"""Check scan input events and result FSM dispatch against a pinned FILESET."""

import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys

from check_skywalk_vtable import add_kc_arguments, native_from_args, require, vtable_symbol


def check(native):
    header = (Path(__file__).resolve().parents[1] /
              "include/IO80211SkywalkABI24G720.hpp").read_text()
    array = "__ZL26gSCAN_MANAGERCallBackArray"
    owners = native.owners.get(array, [])
    require(len(owners) == 1, "missing/ambiguous WCL scan callback array")
    owner = owners[0]
    address = owner.defined[array]
    records = []
    for index in range(19):
        offset = owner.filepos(address + index * 24, 24)
        key, target, adjustment = struct.unpack_from("<QQQ", owner.data, offset)
        records.append((key, native.decode(target), adjustment))
    handlers = {
        "kWCLDriverScanDone24G720":
            "__ZN14WCLScanManager20scanDoneEventHandlerER20bulletinBoardMessage",
        "kWCLDriverScanResult24G720":
            "__ZN14WCLScanManager22ScanResultEventHandlerER20bulletinBoardMessage",
    }
    for constant, handler in handlers.items():
        constants = re.findall(
            rf"^constexpr uint32_t {constant} = (0x[0-9a-fA-F]+|[0-9]+);$",
            header, re.MULTILINE)
        require(len(constants) == 1, f"missing/ambiguous literal {constant}")
        code = int(constants[0], 0)
        matching = [(key, adjustment) for key, target, adjustment in records
                    if handler in native.names_at.get(target, set())]
        require(matching == [((code << 16) | 2, 0)],
                f"driver event {code:#x} does not select {handler}: {matching}")
        require(code != 0x0a, "user-space completion output cannot be used as WCL input")

    # the exact native initializer splits this context into these arrays.
    context = owner.defined.get("__ZL23gfsmSCAN_MANAGERcontext")
    require(context is not None, "missing native scan FSM context")
    for state in range(4):
        offset = owner.filepos(context + (state * 11 + 3) * 2, 2)
        transition = struct.unpack_from("<BB", owner.data, offset)
        expected = (255, 6) if state == 0 else (state, 3)
        require(transition == expected, f"scan-result FSM transition mismatch: {state}")
    offset = owner.filepos(context + 4 * 11 * 2 + 3 * 16, 16)
    target, adjustment = struct.unpack_from("<QQ", owner.data, offset)
    require(adjustment == 0 and "__ZN14WCLScanManager16handleScanResultEPv" in
            native.names_at.get(native.decode(target), set()),
            "native result FSM action does not select handleScanResult")

    expected_slots = {
        0x118: "__ZN10CommonGlue14receiveMessageER17CommonGlueMessage",
        0x128: "__ZN7WCLGlue22receiveMessageInternalER17CommonGlueMessage",
        0x130: "__ZN7WCLGlue11isMsgNeededER23CommonGlueMessageHeader",
    }
    table = vtable_symbol("WCLGlue")
    owners = native.owners.get(table, [])
    require(len(owners) == 1, "missing/ambiguous WCLGlue vtable")
    owner = owners[0]
    for offset, symbol in expected_slots.items():
        target = native.decode(owner.word(owner.defined[table] + 16 + offset))
        require(symbol in native.names_at.get(target, set()),
                f"WCLGlue dispatch mismatch at vptr+{offset:#x}")
    print(f"Scan input ABI {native.build}: both event handlers, four result FSM transitions, "
          "result action and three native glue dispatch slots match.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    add_kc_arguments(parser)
    try:
        check(native_from_args(parser.parse_args()))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Scan completion ABI check failed: {error}", file=sys.stderr)
        sys.exit(1)
