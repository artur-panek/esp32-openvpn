"""Write an explicit UTC clock bootstrap for the example from this computer's clock."""

import argparse
from datetime import datetime, timezone
from pathlib import Path
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1] / "examples/Eduroam/time_config.h")
    args = parser.parse_args()
    now = int(time.time())
    args.output.write_text(
        "#pragma once\n#include <time.h>\n"
        "// UTC epoch from the computer used to prepare this firmware.\n"
        f"constexpr time_t bootstrapTime = {now};\n",
        encoding="ascii",
    )
    print(f"Wrote {args.output} for {datetime.fromtimestamp(now, timezone.utc).isoformat()}.")
    print("Check this computer's clock. Regenerate before flashing; this timestamp does not survive a long period in storage.")


if __name__ == "__main__":
    main()
