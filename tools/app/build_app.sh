#!/bin/sh
# Build the app (universal), sign it, and wrap it in a .dmg.
#
#   tools/app/build_app.sh
#
# Environment (all optional):
#   APP_NAME        application name (default "Christmas Lemmings 2026"); the .dmg is named
#                   after it without spaces, e.g. ChristmasLemmings2026-1.0.0.dmg
#   GAME_DATA_DIR   game files to bundle (default gamefiles/data_mod)
#   APP_BUNDLE_ID   CFBundleIdentifier (default com.example.christmaslemmings2026)
#   SIGN_IDENTITY   codesign identity, e.g. "Developer ID Application: Name (TEAMID)".
#                   Default "-" = ad-hoc (runs on this Mac; other Macs will block it).
#   APP_BUILD_DIR   build folder (default ~/Library/Caches/NewYearLemmings/build-app: kept out of
#                   iCloud-synced folders, which damaged an extracted SDL source tree here)
#   NOTARY_PROFILE  notarytool keychain profile (xcrun notarytool store-credentials ...).
#                   When set, the .dmg is notarised and stapled. Needs a Developer ID identity.
set -e
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
B=${APP_BUILD_DIR:-$HOME/Library/Caches/NewYearLemmings/build-app}
DATA=${GAME_DATA_DIR:-$ROOT/gamefiles/data_mod}
ID=${SIGN_IDENTITY:--}
NAME=${APP_NAME:-Christmas Lemmings 2026}
FILE=$(printf %s "$NAME" | tr -d ' ')

cmake -S . -B $B -DAPP_BUNDLE=ON -DCMAKE_BUILD_TYPE=Release -DGAME_DATA_DIR="$DATA" -DAPP_NAME="$NAME" \
      -DAPP_BUNDLE_ID="${APP_BUNDLE_ID:-com.example.christmaslemmings2026}" >/dev/null
cmake --build $B -j"$(sysctl -n hw.ncpu)" --target newyear_lemmings

APP="$B/$NAME.app"
VERSION=$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$APP/Contents/Info.plist")
echo "architectures: $(lipo -archs "$APP/Contents/MacOS/$NAME")"

xattr -cr "$APP"                      # extended attributes (e.g. provenance) block signing
if [ "$ID" = "-" ]; then
  codesign --force --sign - "$APP"
else
  codesign --force --options runtime --timestamp --sign "$ID" "$APP"
fi
codesign --verify --strict --verbose=1 "$APP"

# make the image next to the build (outside iCloud), check it, then copy it to dist/
IMG="$B/$FILE-$VERSION.dmg"
STAGE=$(mktemp -d)
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
if [ "$ID" = "-" ]; then
  # not notarised: macOS blocks the first launch, so tell players how to allow it
  cat > "$STAGE/If macOS blocks the game.txt" <<EOF
$NAME is not signed by Apple, so macOS blocks it the first time it is opened.

1. Drag "$NAME" into the Applications folder.
2. Open it. macOS says it cannot be opened (or cannot check it for malicious software).
   Click Done (or OK).
3. Open System Settings > Privacy & Security, scroll down to Security, and click
   "Open Anyway" next to the message about "$NAME". Confirm with your password.
4. Open the game again and click "Open Anyway". From then on it opens normally.
EOF
fi
rm -f "$IMG"
hdiutil create -quiet -volname "$NAME" -srcfolder "$STAGE" -format UDZO -fs HFS+ "$IMG"
rm -rf "$STAGE"
[ "$ID" = "-" ] || codesign --force --timestamp --sign "$ID" "$IMG"
hdiutil verify -quiet "$IMG"

if [ -n "$NOTARY_PROFILE" ]; then
  [ "$ID" != "-" ] || { echo "notarising needs SIGN_IDENTITY (Developer ID Application)"; exit 1; }
  xcrun notarytool submit "$IMG" --keychain-profile "$NOTARY_PROFILE" --wait
  xcrun stapler staple "$IMG"
  spctl --assess --type open --context context:primary-signature --verbose "$IMG"
fi

mkdir -p dist
DMG="dist/$FILE-$VERSION.dmg"
cp "$IMG" "$DMG"
cmp "$IMG" "$DMG"
echo "app: $APP"
echo "built $DMG ($(du -h "$DMG" | cut -f1)), signed with: $ID"
