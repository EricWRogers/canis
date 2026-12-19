"""Keep the bootloader's stdout open when the MCP SDK releases its wrapper."""

import os
import sys

from canis_mcp.server import main

if __name__ == "__main__":
    original = sys.stdout
    try:
        with os.fdopen(os.dup(original.fileno()), "w", encoding="utf8") as sys.stdout:
            main()
    finally:
        sys.stdout = original
