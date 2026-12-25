#!/usr/bin/env bash
set -euo pipefail

project_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
unit=snub.service
runtime_dir="$HOME/.local/libexec/snub"
unit_dir="$HOME/.config/systemd/user"
config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/snub"
rule_path=/etc/udev/rules.d/72-snub.rules

make -C "$project_dir" test all

installed_address() {
    [[ -r "$rule_path" ]] || return 0
    sed -n '/^[^#]/s/.*ATTRS{uniq}=="\([^"]*\)".*/\1/p' "$rule_path"
}

controller_uniq=${CONTROLLER_UNIQ:-$("$project_dir/snub" --bluetooth-address || installed_address)}
controller_uniq=${controller_uniq,,}
if [[ -n "$controller_uniq" &&
      ! "$controller_uniq" =~ ^([[:xdigit:]]{2}:){5}[[:xdigit:]]{2}$ ]]; then
    echo "Invalid Bluetooth address: $controller_uniq" >&2
    exit 1
fi

if [[ -n "$controller_uniq" ]]; then
    rule=$(sed "s/@CONTROLLER_UNIQ@/$controller_uniq/g" "$project_dir/72-snub.rules.in")
else
    rule=$(sed '/@CONTROLLER_UNIQ@/d' "$project_dir/72-snub.rules.in")
fi

rule_changed=0
if [[ "$(sed '/^#/d;/^$/d' "$rule_path" 2>/dev/null || true)" != "$rule" ]]; then
    rule_changed=1
    echo "Installing the udev rule (sudo required)..."
    sudo install -m 0644 /dev/stdin "$rule_path" <<<"$rule"
    sudo udevadm control --reload-rules
    sudo udevadm trigger --subsystem-match=misc --sysname-match=uinput
fi

install -d -m 0755 "$runtime_dir" "$unit_dir"
install -m 0755 "$project_dir/snub" "$runtime_dir/snub"
rm -f -- "$runtime_dir/run.sh"
if [[ ! -e "$config_dir/snub.conf" ]]; then
    install -d -m 0755 "$config_dir"
    install -m 0644 "$project_dir/snub.conf" "$config_dir/snub.conf"
fi

install -m 0644 "$project_dir/$unit" "$unit_dir/$unit"
systemctl --user daemon-reload
systemctl --user enable "$unit"
systemctl --user restart "$unit"
make -C "$project_dir" clean

echo
echo "Installed and started $unit. Settings: $config_dir/snub.conf"
if [[ -z "$controller_uniq" ]]; then
    echo "No Bluetooth controller was found, so only USB is set up. To add"
    echo "Bluetooth, connect the controller over Bluetooth and run this again."
elif [[ "$rule_changed" == 1 ]]; then
    echo "Turn the controller off and on once so the new udev rule applies."
fi
