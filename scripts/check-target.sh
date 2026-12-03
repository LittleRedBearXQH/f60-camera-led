#!/bin/sh
set -eu
expected_release=6.18.54-changxing60-bringup4
expected_config=27b5353cfa0bec324b68028b9253ccdd321db1cb4976926a2a20e9940ea0dd43
expected_btf=8b80d59a7e4f216d114a0f8ad47cd05e80c904ab9cd1c24de4c4cee18ba93128
actual_release=$(uname -r)
if [ "$actual_release" != "$expected_release" ]; then
 echo "Kernel mismatch: $actual_release (expected $expected_release)" >&2
 exit 1
fi
actual_config=$(zcat /proc/config.gz | sha256sum | cut -d ' ' -f 1)
if [ "$actual_config" != "$expected_config" ]; then
 echo 'Kernel config mismatch. Rebuild for this kernel before testing.' >&2
 exit 1
fi
if [ -r /sys/kernel/btf/vmlinux ]; then
 actual_btf=$(sha256sum /sys/kernel/btf/vmlinux | cut -d ' ' -f 1)
 if [ "$actual_btf" != "$expected_btf" ]; then
  echo 'Running BTF differs from the recorded target. Recheck ABI before testing.' >&2
  exit 1
 fi
fi
echo 'Recorded target release/config/BTF match. This check does not prove hardware functionality.'
echo 'No modules loaded and no hardware registers changed.'
