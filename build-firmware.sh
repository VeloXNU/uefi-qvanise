#!/usr/bin/env bash
# Build isolated UEFI release artifacts using vendor/ symlinks (no hardcoded artifacts/ paths).
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
  echo "Usage: $0 <build-output-dir> [kit-root]" >&2
  exit 2
fi

src=$(cd "$(dirname "$0")" && pwd)
d=$(realpath -m "$1")
if [ "$#" -eq 2 ]; then
  kit=$(realpath "$2")
else
  # Default: parent of src/ (works for both main checkout and git worktrees inside lanes/<id>/worktree)
  kit=$(realpath "$src/..")
  if [ ! -d "$kit/vendor" ] && [ -d "$kit/../../vendor" ]; then
    kit=$(realpath "$kit/../..")
  elif [ ! -d "$kit/vendor" ] && [ -d "$kit/../../../vendor" ]; then
    kit=$(realpath "$kit/../../..")
  fi
fi

vendor="$kit/vendor"
test -d "$vendor/edk2-mu/Mu_Basecore"
test -d "$vendor/capture-nt01-1.0.31"
test -d "$vendor/unixnu-core"
test -f "$vendor/bootstrap-fat"
test -f "$vendor/reference-layout-h"

rm -rf "$d"
mkdir -p "$d/uefi" "$d/release"
for name in .git Mu_Basecore Common Silicon; do
  ln -s "$(realpath "$vendor/edk2-mu/$name")" "$d/uefi/$name"
done
cp -a "$src/loader" "$d/darwin-root"
cp -a "$(realpath "$vendor/edk2-conf")" "$d/conf"

export UNIXNU_EDK2="$d/uefi/Mu_Basecore"
export CONF_PATH="$d/conf"
export CLANG_BIN=${CLANG_BIN:-/usr/lib/llvm-20/bin/}
export JOBS=${JOBS:-12}

bash "$d/darwin-root/scripts/build-darwinboot.sh" > "$d/loader.log" 2>&1
cp "$d/darwin-root/build/DarwinBoot/DEBUG_CLANGPDB/AARCH64/DarwinBoot.efi" "$d/release/"

export PYTHONPATH="$(realpath "$vendor/unixnu-core/scripts")"
export NT01_ALLOW_CAPTURED_RAM=1
export NT01_UNIXNU_CORE="$(realpath "$vendor/unixnu-core")"
if [ "${NT01_VELOBOOT:-0}" != 1 ]; then
  export NT01_XNU_FAT="$(realpath "$vendor/bootstrap-fat")"
else
  unset NT01_XNU_FAT || true
fi
export NT01_DARWINBOOT_EFI="$d/release/DarwinBoot.efi"
export NT01_FB_LOG=1 NT01_FB_LOGO=1 NT01_BDS_SPLASH=0 NT01_BDS_SPLASH_BARS=0
export NT01_BDS_WDT_SMC=0 NT01_BDS_TIMER=0 NT01_RAMCON_MAP=1
export NT01_BDS_EARLY_CHECKPOINT=1 NT01_XNU_NO_FINAL_PET=1

bash "$src/board/scripts/build-mu-diagnostics.sh" \
  "$d/uefi" "$(realpath "$vendor/capture-nt01-1.0.31")" "$src/layout.toml" "$d/output" \
  > "$d/firmware.log" 2>&1

build="$d/uefi/Build/qvaniseXnuFirstEntry/RELEASE_CLANGPDB"
cp "$build/FV/"{FVMAIN_COMPACT.Fv.map,SILICIUM_UEFI.fd} "$build/AARCH64/Nt01ProbeBds.efi" "$d/release/"
if [ "${NT01_VELOBOOT:-0}" != 1 ]; then
  cmp "$(realpath "$vendor/reference-layout-h")" "$d/output/platform/qvanisePkg/DiagnosticLayout.h"
  cp "$d/output/first-entry-inputs.json" "$d/release/baseline-inputs.json"
  NT01_FV_BASELINE="$(realpath "$vendor/reference-fv-baseline")" python3 "$src/verify-fv.py" "$d/release" > "$d/release/fv-proof.json"
fi
(cd "$d/release" && sha256sum DarwinBoot.efi Nt01ProbeBds.efi SILICIUM_UEFI.fd FVMAIN_COMPACT.Fv.map > SHA256SUMS)
