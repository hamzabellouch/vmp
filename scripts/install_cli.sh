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
        ASSET_PATTERN="VMP-.*-Linux-x86_64\.tar\.gz"
        ;;
    Darwin)
        ASSET_PATTERN="VMP-.*-macOS-.*\.tar\.gz"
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

DOWNLOAD_URL=""
if command -v curl >/dev/null 2>&1; then
    API_JSON="$(curl -fsSL -H "User-Agent: VMP-CLI-Installer" "https://api.github.com/repos/${REPO}/releases/latest" || true)"
    DOWNLOAD_URL="$(printf '%s\n' "${API_JSON}" | grep -Eo "https://[^\"]+${ASSET_PATTERN}" | head -n 1 || true)"
fi

if [ -n "${DOWNLOAD_URL}" ]; then
    ARCHIVE_PATH="${TMP_DIR}/vmp.tar.gz"
    echo "Downloading ${DOWNLOAD_URL}..."
    curl -fsSL -L "${DOWNLOAD_URL}" -o "${ARCHIVE_PATH}"

    CLI_MEMBER="$(tar -tzf "${ARCHIVE_PATH}" | grep -E '/bin/vmp-cli$' | head -n 1 || true)"
    if [ -z "${CLI_MEMBER}" ]; then
        echo "Error: bin/vmp-cli not found inside release archive." >&2
        exit 1
    fi

    tar -xzf "${ARCHIVE_PATH}" -C "${TMP_DIR}" "${CLI_MEMBER}"
    cp -f "${TMP_DIR}/${CLI_MEMBER}" "${TARGET_BIN}"
elif [ -f "cli/CMakeLists.txt" ] && command -v cmake >/dev/null 2>&1; then
    echo "No pre-built GitHub release found; building vmp-cli from local source..."
    cmake -B "${TMP_DIR}/build" -S . -DCMAKE_BUILD_TYPE=Release
    cmake --build "${TMP_DIR}/build" --target vmp_cli -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    cp -f "${TMP_DIR}/build/cli/vmp-cli" "${TARGET_BIN}"
else
    echo "Error: Could not find a release asset matching ${ASSET_PATTERN} in ${REPO}." >&2
    exit 1
fi

chmod +x "${TARGET_BIN}"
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
