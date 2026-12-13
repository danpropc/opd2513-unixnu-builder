#!/usr/bin/env bash
# Reconstructs the complete verified OnePlus Pad 3 Pro (OPD2513 / iceland)
# UniXNU macOS 27.3 workspace on any Linux/WSL2/macOS host from pins.json + overlays/.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK_DIR="${1:-$REPO_ROOT/workspace}"
CHECKOUTS_DIR="$WORK_DIR/checkouts"
mkdir -p "$CHECKOUTS_DIR" "$WORK_DIR/inputs"

clone_pinned() {
  local name="$1"
  local url="$2"
  local commit="$3"
  local dst="$CHECKOUTS_DIR/$name"
  if [[ -d "$dst/.git" ]]; then
    echo "== $name already exists at $dst, fetching $commit =="
    git -C "$dst" fetch --depth 1 origin "$commit" || true
  else
    echo "== Cloning $name ($url @ ${commit:0:12}) =="
    git clone --depth 1 "$url" "$dst"
    git -C "$dst" fetch --depth 1 origin "$commit" || true
  fi
  git -C "$dst" checkout "$commit" || true
  # Compatibility symlink at $WORK_DIR/<name> -> checkouts/<name> (if not already a real directory)
  if [[ ! -e "$WORK_DIR/$name" || -L "$WORK_DIR/$name" ]]; then
    ln -sfn "checkouts/$name" "$WORK_DIR/$name"
  fi
}

clone_pinned "UniXNU" "https://github.com/UniXNU/UniXNU.git" "7b1237932be1c66c85b39ddb702e1473deb1cc3b"
git -C "$CHECKOUTS_DIR/UniXNU" submodule update --init --depth 1 drivers/DarwinBoot drivers/QcomGeniSpi
clone_pinned "UniXNU-iceland" "https://github.com/zhangxucheng018/UniXNU-iceland.git" "4600ec2a65bd16abdb7c97958afa62559ac1cc14"
git -C "$CHECKOUTS_DIR/UniXNU-iceland" submodule update --init --recursive --depth 1
clone_pinned "UniXNU-sm8850-common" "https://github.com/Sunshineix/UniXNU-sm8850-common.git" "01dc053d5bc4a8590b4f66a65761bbb998de8066"
clone_pinned "uefi-iceland" "https://github.com/Project-Silicium/Mu-Silicium.git" "08427148f2f344615b0106922aefdfaea6f1269c"
if [[ "${SKIP_UEFI_SUBMODULES:-0}" != "1" ]]; then
  git -C "$CHECKOUTS_DIR/uefi-iceland" submodule update --init --depth 1 \
    Common/Mu Common/Mu_OEM_Sample Silicium-ACPI Silicon/Silicium/OpensslPkg/Library/OpensslLib/openssl
fi
clone_pinned "UniXNU-sheng" "https://github.com/UniXNU/UniXNU-sheng.git" "632d260efe314b07a481d260367b4d4984a2c4b2"
git -C "$CHECKOUTS_DIR/UniXNU-sheng" submodule update --init --depth 1 \
  drivers/Ath12kWifi drivers/ShengHidInput drivers/QcaBluetooth drivers/QcomDwc3
clone_pinned "NativeMetal" "https://github.com/UniXNU/NativeMetal.git" "83ab115eccccf2b8f8c9e325257232f54fc6b5ea"

echo "== Applying verified OPD2513 overlays =="
cp -a "$REPO_ROOT/overlays/UniXNU/." "$CHECKOUTS_DIR/UniXNU/"
cp -a "$REPO_ROOT/overlays/UniXNU-iceland/." "$CHECKOUTS_DIR/UniXNU-iceland/"
cp -a "$REPO_ROOT/overlays/UniXNU-sm8850-common/." "$CHECKOUTS_DIR/UniXNU-sm8850-common/"
cp -a "$REPO_ROOT/overlays/uefi-iceland/." "$CHECKOUTS_DIR/uefi-iceland/"

echo ""
echo "Workspace restored at: $WORK_DIR (checkouts in $CHECKOUTS_DIR)"
echo "Next verification commands:"
echo "  cd \"$CHECKOUTS_DIR/UniXNU\""
echo "  ./unixnu defconfig iceland_macos_defconfig -D ../UniXNU-iceland"
echo "  ./unixnu fetch && ./unixnu tree"
echo "  ./unixnu build package && ./unixnu build firmware --uefi ../uefi-iceland"
