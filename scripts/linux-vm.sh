#!/bin/bash
set -euo pipefail
case "${1:-}" in ""|--no-appimage) ;; *) exit 2 ;; esac
arch=${2:-x86_64}
case "$arch" in
 x86_64) machine=(-machine q35 -accel tcg,thread=multi -cpu max) ;;
 aarch64)
   firmware=$(python3 -c 'import shutil,pathlib;print(pathlib.Path(shutil.which("qemu-system-aarch64")).resolve().parents[1]/"share/qemu/edk2-aarch64-code.fd")')
   machine=(-machine virt -bios "$firmware")
   if [[ $(uname -m) == arm64 ]]; then machine+=(-accel hvf -cpu host); else machine+=(-accel tcg,thread=multi -cpu max); fi
   stage=$(mktemp -d build/arm-stage.XXXXXX)
   trap 'rm -rf "$stage"' EXIT
   bash scripts/arm-tools.sh "$stage" "${1:-}" ;;
 *) exit 2 ;;
esac
cache=${VLUA_CACHE:-"$HOME/.local/share/visual-lua-release"}
disk="$cache/vms/$arch/builder.qcow2"
test -r "$disk" && test -r "$cache/ssh/id_ed25519" && test -r "$cache/ssh/known_hosts" || { echo "Missing prepared Visual Lua $arch worker in $cache" >&2; exit 1; }
port=$(python3 -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1])')
sshargs=(-F /dev/null -i "$cache/ssh/id_ed25519" -o BatchMode=yes -o IdentitiesOnly=yes -o StrictHostKeyChecking=yes -o HostKeyAlias=visual-lua-release-$arch -o "UserKnownHostsFile=$cache/ssh/known_hosts" -o ConnectTimeout=4)
guest() { ssh "${sshargs[@]}" -p "$port" builder@127.0.0.1 "$@"; }
"qemu-system-$arch" "${machine[@]}" -m 6144 -smp 4 -display none -monitor none -serial file:build/linux-$arch-console.log \
 -drive "file=$disk,format=qcow2,if=virtio,snapshot=on" \
 -netdev "user,id=net0,restrict=on,hostfwd=tcp:127.0.0.1:$port-:22" -device virtio-net-pci,netdev=net0 \
 -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 &
pid=$!
cleanup() {
 kill "$pid" 2>/dev/null || true
 wait "$pid" || true
 if [[ $arch == aarch64 ]]; then rm -rf "$stage"; fi
}
trap cleanup EXIT
for ((i=0;i<180;i++)); do
 kill -0 "$pid" || exit 1
 if guest true 2>build/linux-$arch-ssh.log; then break; fi
 sleep 3
done
guest true || { cat build/linux-$arch-ssh.log >&2; exit 1; }
if [[ $arch == aarch64 ]]; then
 COPYFILE_DISABLE=1 tar --no-xattrs --no-acls --no-fflags -cf - -C "$stage" . | guest 'mkdir -p dstools && cd dstools && tar xf - && sudo -n dpkg -i x11-common.deb libice6.deb libsm6.deb'
fi
COPYFILE_DISABLE=1 tar --no-xattrs --no-acls --no-fflags -cf - -T scripts/linux-files.txt | guest "mkdir -p dstudio && cd dstudio && tar xf - && DITHER_VM_QT=$arch bash scripts/linux.sh ${1:-}"
for suffix in '' .tar.gz .AppImage; do
 if [[ $suffix == .AppImage && ${1:-} == --no-appimage ]]; then continue; fi
 artifact=DitherStudio-linux-$arch$suffix
 scp "${sshargs[@]}" -P "$port" "builder@127.0.0.1:dstudio/dist/$artifact" "build/$artifact.part"
 mv "build/$artifact.part" "dist/$artifact"
done
