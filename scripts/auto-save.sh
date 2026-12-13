#!/usr/bin/env bash
# Auto-save helper: syncs local overlay modifications (optional), handoff.md,
# scripts, and safe text device-dumps, then commits and pushes to GitHub.
# Strictly respects .gitignore (NEVER pushes raw partitions, IPSW, or vendor blobs).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MSG="${1:-chore(autosave): sync OPD2513 UniXNU progress $(date -u +%Y-%m-%dT%H:%M:%SZ)}"

cd "$REPO_ROOT"

# If a live workspace exists alongside or inside workspace/, sync our tracked overlays automatically
for CANDIDATE in "/home/antigravity/opd2513-unixnu" "$REPO_ROOT/workspace"; do
  if [[ -d "$CANDIDATE/uefi-iceland/Platforms/OnePlus/icelandPkg" ]]; then
    cp -a "$CANDIDATE/uefi-iceland/Platforms/OnePlus/icelandPkg/." "$REPO_ROOT/overlays/uefi-iceland/Platforms/OnePlus/icelandPkg/"
    cp -a "$CANDIDATE/uefi-iceland/Resources/Configs/iceland.toml" "$REPO_ROOT/overlays/uefi-iceland/Resources/Configs/iceland.toml"
    cp -a "$CANDIDATE/uefi-iceland/BootShim/BootShim.S" "$REPO_ROOT/overlays/uefi-iceland/BootShim/BootShim.S"
  fi
  if [[ -f "$CANDIDATE/UniXNU-sm8850-common/dts/sm8850.dtsi" ]]; then
    cp -a "$CANDIDATE/UniXNU-sm8850-common/dts/sm8850.dtsi" "$REPO_ROOT/overlays/UniXNU-sm8850-common/dts/sm8850.dtsi"
    cp -a "$CANDIDATE/UniXNU-sm8850-common/patches/xnu-12377/." "$REPO_ROOT/overlays/UniXNU-sm8850-common/patches/xnu-12377/"
  fi
  if [[ -f "$CANDIDATE/UniXNU-iceland/patches/xnu-12377/iceland-arm64e-ptmf-workloop.patch" ]]; then
    cp -a "$CANDIDATE/UniXNU-iceland/patches/xnu-12377/iceland-arm64e-ptmf-workloop.patch" \
          "$REPO_ROOT/overlays/UniXNU-iceland/patches/xnu-12377/iceland-arm64e-ptmf-workloop.patch"
  fi
  if [[ -f "$CANDIDATE/handoff.md" ]]; then
    cp -a "$CANDIDATE/handoff.md" "$REPO_ROOT/handoff.md"
  fi
done

git add -A
if git diff --cached --quiet; then
  echo "No changes to save."
  exit 0
fi

git status --short
git commit -m "$MSG"
git push origin HEAD
echo "Saved and pushed to GitHub successfully!"
