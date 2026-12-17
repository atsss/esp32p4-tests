#!/usr/bin/env bash
# Manage the per-device OpenAI API key stored in the "creds" NVS partition.
#
# Usage:   tools/provision.sh <serial-port>            write a key
#          tools/provision.sh <serial-port> --check    show whether a key is stored
#          tools/provision.sh <serial-port> --erase    remove the key
#
# Writing: the key is read from the OPENAI_API_KEY environment variable, or typed
# in at a hidden prompt. It is never taken as a command-line argument, so it does
# not end up in shell history or in `ps` output. The temporary files that hold it
# live in a private directory and are deleted on exit.
#
# --check never prints the key: only the partition location, the key length and
# its last 4 characters.
#
# Requirements: ESP-IDF activated (IDF_PATH set) and the firmware already flashed,
# because the partition table is read from the board.

PARTITION=creds
NAMESPACE=device
KEY_NAME=openai_key
PART_SIZE=0x6000

# Print a one-line summary of the key found in a dump of the creds partition
# (the output of nvs_tool.py -d minimal, on stdin). Never prints the key itself.
# Exit status: 0 if a key is stored, 1 if not.
summarize_key() {
    local value
    value="$(tr -d "\000" | sed -n -E "s/^ *${NAMESPACE}:${KEY_NAME} = ([^ ]+) *\$/\\1/p" | head -n 1)"
    if [[ -z "$value" ]]; then
        echo "Key:       none stored"
        return 1
    fi
    echo "Key:       stored (${#value} chars, ends with ...${value: -4})"
}

main() {
    set -euo pipefail

    local port="${1:-}"
    local action="${2:-write}"
    if [[ -z "$port" ]]; then
        echo "usage: $0 <serial-port> [--check|--erase]" >&2
        exit 2
    fi
    if [[ -z "${IDF_PATH:-}" ]]; then
        echo "error: ESP-IDF is not activated (IDF_PATH is not set)" >&2
        exit 1
    fi

    local parttool="$IDF_PATH/components/partition_table/parttool.py"
    local nvsgen="$IDF_PATH/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    local nvstool="$IDF_PATH/components/nvs_flash/nvs_partition_tool/nvs_tool.py"

    if [[ "$action" == "--erase" ]]; then
        python "$parttool" -p "$port" erase_partition --partition-name "$PARTITION"
        echo "Erased the \"$PARTITION\" partition."
        exit 0
    fi

    if [[ "$action" == "--check" ]]; then
        local info
        if ! info="$(python "$parttool" -p "$port" get_partition_info --partition-name "$PARTITION" --info offset size 2>&1)"; then
            echo "Partition: \"$PARTITION\" NOT found on the board. Flash the firmware first (idf.py flash)." >&2
            echo "$info" | tail -n 3 >&2
            exit 1
        fi
        echo "Partition: \"$PARTITION\" found (offset and size: $(echo "$info" | tail -n 1))"

        local work
        work="$(mktemp -d)"
        chmod 700 "$work"
        trap 'rm -rf "$work"' EXIT
        python "$parttool" -p "$port" read_partition --partition-name "$PARTITION" --output "$work/creds.bin" >/dev/null
        if python "$nvstool" "$work/creds.bin" -d minimal 2>/dev/null | summarize_key; then
            exit 0
        fi
        echo "Provision one with: tools/provision.sh <port>"
        exit 1
    fi

    local key="${OPENAI_API_KEY:-}"
    if [[ -z "$key" ]]; then
        read -rsp "OpenAI API key (input hidden): " key
        echo
    fi
    if [[ ${#key} -lt 10 || "$key" == *[,\"[:space:]]* ]]; then
        echo "error: the key looks invalid (too short, or contains a comma, quote or whitespace)" >&2
        exit 1
    fi

    local work
    work="$(mktemp -d)"
    chmod 700 "$work"
    trap 'rm -rf "$work"' EXIT

    umask 077
    printf 'key,type,encoding,value\n%s,namespace,,\n%s,data,string,%s\n' \
        "$NAMESPACE" "$KEY_NAME" "$key" > "$work/creds.csv"

    python "$nvsgen" generate "$work/creds.csv" "$work/creds.bin" "$PART_SIZE" >/dev/null
    python "$parttool" -p "$port" write_partition --ignore-readonly --partition-name "$PARTITION" --input "$work/creds.bin"

    echo "Provisioned the \"$PARTITION\" partition (key ends with ...${key: -4}). Reset the board to use it."
}

# Run main only when executed, so the helper above can be sourced for testing.
if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    main "$@"
fi
