#!/usr/bin/env bash
set -euo pipefail

# Installs VMP CLI (vmp-cli) on Linux or macOS directly from the terminal.
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/hamzabellouch/vmp/main/scripts/install_cli.sh | bash

REPO="hamzabellouch/vmp"
INSTALL_DIR="${HOME}/.local/bin"
TARGET_BIN="${INSTALL_DIR}/vmp-cli"
ALIAS_BIN="${INSTALL_DIR}/vmp_cli"

OS="$(uname -s)"
ARCH="$(uname -m)"

case "${OS}" in
    Linux)
        CLI_URL="https://raw.githubusercontent.com/${REPO}/cli/linux-x86_64/vmp-cli"
        ;;
    Darwin)
        CLI_URL="https://raw.githubusercontent.com/${REPO}/cli/macos-arm64/vmp-cli"
        ;;
    *)
        echo "Unsupported OS: ${OS}" >&2
        exit 1
        ;;
esac

echo "=== Installing VMP CLI for ${OS} (${ARCH}) ==="
mkdir -p "${INSTALL_DIR}"

TMP_DIR="$(mktemp -d)"
cleanup() {
    rm -rf "${TMP_DIR}"
}
trap cleanup EXIT

TMP_BIN="${TMP_DIR}/vmp-cli"
if command -v curl >/dev/null 2>&1 && curl -fsSL --proto '=https' --proto-redir '=https' -L "${CLI_URL}" -o "${TMP_BIN}" && [ -s "${TMP_BIN}" ]; then
    install -m 755 "${TMP_BIN}" "${TARGET_BIN}.new"
    mv -f "${TARGET_BIN}.new" "${TARGET_BIN}"
elif [ -f "cli/CMakeLists.txt" ] && command -v cmake >/dev/null 2>&1; then
    echo "Prebuilt CLI binary not yet available on cli branch; building from local source..."
    cmake -B "${TMP_DIR}/build" -S . -DCMAKE_BUILD_TYPE=Release
    cmake --build "${TMP_DIR}/build" --target vmp_cli -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    install -m 755 "${TMP_DIR}/build/cli/vmp-cli" "${TARGET_BIN}.new"
    mv -f "${TARGET_BIN}.new" "${TARGET_BIN}"
else
    echo "Error: Failed to download VMP CLI from ${CLI_URL}." >&2
    exit 1
fi

ln -sf "${TARGET_BIN}" "${ALIAS_BIN}"

# Ensure ~/.local/bin is in PATH for future shells
if [[ ":${PATH}:" != *":${INSTALL_DIR}:"* ]]; then
    SHELL_RC="${HOME}/.bashrc"
    if [ "${OS}" = "Darwin" ] || [ -n "${ZSH_VERSION:-}" ] || [ "${SHELL:-}" = "/bin/zsh" ]; then
        SHELL_RC="${HOME}/.zshrc"
    fi
    if [ -f "${SHELL_RC}" ]; then
        if ! grep -q "${INSTALL_DIR}" "${SHELL_RC}" 2>/dev/null; then
            printf '\nexport PATH="%s:$PATH"\n' "${INSTALL_DIR}" >> "${SHELL_RC}"
            echo "Added ${INSTALL_DIR} to PATH in ${SHELL_RC}"
        fi
    else
        printf 'export PATH="%s:$PATH"\n' "${INSTALL_DIR}" >> "${SHELL_RC}"
        echo "Added ${INSTALL_DIR} to PATH in ${SHELL_RC}"
    fi
    export PATH="${INSTALL_DIR}:${PATH}"
fi

echo ""
"${TARGET_BIN}" --version
echo "Installed successfully to: ${TARGET_BIN}"
echo "Run 'vmp-cli --help' or 'vmp_cli --help' (open a new terminal or run 'source ~/.bashrc' / 'source ~/.zshrc' if needed)."
