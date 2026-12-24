#!/bin/sh
# Makes the version for TestFlight, without the user's own Acorn logo (the public one is used). Uploads nothing: the archive
# opens in Xcode's Organizer, "Distribute App". The build number is the number of commits, so commit first.
set -e
cd "$(dirname "$0")/RetroNano"
build=$(git rev-list --count HEAD)
archive="$HOME/Library/Developer/Xcode/Archives/$(date +%Y-%m-%d)/TangoLauncher $build.xcarchive"
work="${TMPDIR:-/tmp}/multicore-testflight"
mkdir -p "$work"
xcodegen -q
xcodebuild archive -project RetroNano.xcodeproj -scheme TangoLauncher -destination 'generic/platform=iOS' -archivePath "$archive" \
  -derivedDataPath "$work/dd" -allowProvisioningUpdates CURRENT_PROJECT_VERSION="$build" \
  EXCLUDED_SOURCE_FILE_NAMES=logo_acorn_own.png > "$work/archive.log" 2>&1 || { grep error: "$work/archive.log"; exit 1; }
app="$archive/Products/Applications/TangoLauncher.app"
test ! -e "$app/logo_acorn_own.png" || { echo "the private logo is in it: don't upload"; exit 1; }
echo "$archive"
plutil -extract CFBundleShortVersionString raw "$app/Info.plist"
plutil -extract CFBundleVersion raw "$app/Info.plist"
