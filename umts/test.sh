#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
cd "$(dirname "$0")"
exe=$(mktemp)
trap 'rm -f "$exe"' EXIT
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 -I../nomodem/apps/umts_prach/main test_adapter.c -o "$exe"
"$exe"
