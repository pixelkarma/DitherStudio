#!/bin/bash
set -euo pipefail
case "${1:-}" in ""|--no-appimage) ;; *) exit 2 ;; esac
cache=${VLUA_CACHE:-"$HOME/.local/share/visual-lua-release"}
disk="$cache/vms/x86_64/builder.qcow2"
test -r "$disk" && test -r "$cache/ssh/id_ed25519" && test -r "$cache/ssh/known_hosts" || { echo "Missing prepared Visual Lua x86_64 worker in $cache" >&2; exit 1; }
port=$(python3 -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1])')
sshargs=(-F /dev/null -i "$cache/ssh/id_ed25519" -o BatchMode=yes -o IdentitiesOnly=yes -o StrictHostKeyChecking=yes -o HostKeyAlias=visual-lua-release-x86_64 -o "UserKnownHostsFile=$cache/ssh/known_hosts" -o ConnectTimeout=4)
guest() { ssh "${sshargs[@]}" -p "$port" builder@127.0.0.1 "$@"; }
qemu-system-x86_64 -machine q35 -accel tcg,thread=multi -cpu max -m 6144 -smp 4 -display none -monitor none -serial file:build/linux-console.log \
 -drive "file=$disk,format=qcow2,if=virtio,snapshot=on" \
 -netdev "user,id=net0,restrict=on,hostfwd=tcp:127.0.0.1:$port-:22" -device virtio-net-pci,netdev=net0 \
 -object rng-random,id=rng0,filename=/dev/urandom -device virtio-rng-pci,rng=rng0 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" || true' EXIT
for ((i=0;i<180;i++)); do
 kill -0 "$pid" || exit 1
 if guest true 2>build/linux-ssh.log; then break; fi
 sleep 3
done
guest true || { cat build/linux-ssh.log >&2; exit 1; }
COPYFILE_DISABLE=1 tar --no-xattrs --no-acls --no-fflags -cf - -T scripts/linux-files.txt | guest "mkdir -p dstudio && cd dstudio && tar xf - && DITHER_VM_QT=1 bash scripts/linux.sh ${1:-}"
for suffix in '' .tar.gz .AppImage; do
 if [[ $suffix == .AppImage && ${1:-} == --no-appimage ]]; then continue; fi
 artifact=DitherStudio-linux-x86_64$suffix
 scp "${sshargs[@]}" -P "$port" "builder@127.0.0.1:dstudio/dist/$artifact" "build/$artifact.part"
 mv "build/$artifact.part" "dist/$artifact"
done
