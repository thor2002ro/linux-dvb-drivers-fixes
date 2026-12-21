#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
set -eo pipefail
[[ $# == 3 ]] || exit 2
export LC_ALL=C
kernelver=$1
kernel_source_dir=$(cd "$2" && pwd -P)
source_tree=${3%/}
[[ -n $source_tree ]] || exit 1
source ./dkms.conf
command -v dkms >/dev/null || { echo "Install DKMS first." >&2; exit 1; }
./firmware/install.sh --check

sudo_cmd=()
if (( $(id -u) != 0 )); then sudo_cmd=(sudo); fi
prefix=$source_tree/$PACKAGE_NAME-
source_dir=$prefix$PACKAGE_VERSION
args=(-m "$PACKAGE_NAME" --sourcetree "$source_tree")
kernel_args=(-k "$kernelver" --kernelsourcedir "$kernel_source_dir")
[[ ! -L $source_dir ]] || { echo "Refusing symlink: $source_dir" >&2; exit 1; }
"${sudo_cmd[@]}" install -d -- "$source_dir"
"${sudo_cmd[@]}" cp -a Makefile dkms.conf dkms-install.sh firmware upstream "$source_dir/"
"${sudo_cmd[@]}" make -C "$source_dir" clean

# Normalize the package/version separator used by older DKMS releases.
package_status() {
    "${sudo_cmd[@]}" dkms status --sourcetree "$source_tree" |
        sed -n -e "s|^$PACKAGE_NAME, |$PACKAGE_NAME/|" -e "s|^$PACKAGE_NAME/||p"
}

installed_status() {
    package_status | awk -F ', |: ' -v v="$PACKAGE_VERSION" -v k="$kernelver" '
        $1 == v && $2 == k && $4 ~ /^installed( |$)/ { ok=1 }
        { print }
        END {
            if (!ok) {
                print "DKMS did not confirm installation for " k ". Stopping cleanup." > "/dev/stderr"
                exit 1
            }
        }'
}

current=$(package_status | awk -F '[,:]' -v v="$PACKAGE_VERSION" '$1 == v')
if [[ -z $current ]]; then
    "${sudo_cmd[@]}" dkms add "${args[@]}" -v "$PACKAGE_VERSION" "${kernel_args[@]}"
fi
for action in build install; do
    "${sudo_cmd[@]}" dkms "$action" "${args[@]}" -v "$PACKAGE_VERSION" "${kernel_args[@]}" --force
done

status=$(installed_status)
version_status() {
    installed_status | awk -F '[,:]' -v v="$1" '$1 == v'
}

# Include orphaned source copies as well as registrations without a source copy.
versions=$({
    awk -F '[,:]' '{print $1}' <<< "$status"
    for dir in "$prefix"*; do printf '%s\n' "${dir#"$prefix"}"; done
} | sort -V | uniq)

while IFS= read -r version; do
    [[ $version == "$PACKAGE_VERSION" ]] && break
    [[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || continue

    # Recheck all kernels and architectures immediately before removing a version.
    records=$(version_status "$version")
    if [[ -n $records ]]; then
        while IFS= read -r line; do
            case "$line" in
                "$version: added"|"$version, "*": built"|"$version, "*": built (original modules exist)"|\
                "$version, "*": built (original_module exists)") ;;
                *) continue 2 ;;
            esac
        done <<< "$records"
        "${sudo_cmd[@]}" dkms remove "${args[@]}" -v "$version" --all
        remaining=$(version_status "$version")
        if [[ -n $remaining ]]; then
            echo "DKMS still lists $version. Keeping its sources." >&2
            exit 1
        fi
    fi

    # Delete only the layout staged by this installer, never a linked checkout.
    dir=$prefix$version
    [[ -d $dir && ! -L $dir && ! -L $dir/dkms.conf && -f $dir/dkms.conf &&
       -f $dir/Makefile && -d $dir/upstream && -d $dir/firmware ]] || continue
    grep -Fxq "PACKAGE_NAME=\"$PACKAGE_NAME\"" "$dir/dkms.conf" || continue
    grep -Fxq "PACKAGE_VERSION=\"$version\"" "$dir/dkms.conf" || continue
    extra=$(find "$dir" -mindepth 1 -maxdepth 1 ! -name Makefile ! -name dkms.conf \
        ! -name dkms-install.sh ! -name firmware ! -name upstream -print -quit)
    [[ -z $extra ]] || continue
    echo "Removing obsolete DKMS sources: $dir"
    "${sudo_cmd[@]}" rm -rf --one-file-system -- "$dir"
done <<< "$versions"
