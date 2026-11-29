#!/bin/bash

set -e
read -p "Your computer will restart automatically once ImageIO Plus has finished uninstalling. Press return to continue."

RES=/System/Library/Frameworks/ImageIO.framework/Versions/A/Resources
ORIGINALS="libGIF libJP2 libJPEG libOpenEXR libPng libRadiance libTIFF"
ADDED="libImageIOPlus libWebP libAVIF libJXL libHEIF libQOI libSGI libMPO libPSD"
LSREGISTER=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
CORETYPES=/System/Library/CoreServices/CoreTypes.bundle

WORK=$(mktemp -d /private/tmp/ImageIOPlusUninstall.XXXXXX)
cd "$WORK"



# === Download Apple's original image libraries. Security Update 2016-004 for Mavericks is the smallest
# Apple package that contains them; it has the 10.9.5 (13F1911) versions.

echo "Downloading Security Update 2016-004 from Apple (371 MB)..."
curl -f --progress-bar http://swcdn.apple.com/content/downloads/63/01/041-88446-A_AI0EXM8N26/wlglj8xbhacww0zt8rtv5n1o9dkpl72ozq/SecUpd2016-004Mavericks.pkg -o SecUpd2016-004Mavericks.pkg

echo "Verifying integrity of downloaded data..."
echo "fd71517772928b35e773276b300ef30e0d264ed9d030bf3862625cab5513d1b5  SecUpd2016-004Mavericks.pkg" | shasum -a 256 -c

echo "Unpacking the original libraries..."
tar -xOf SecUpd2016-004Mavericks.pkg Payload | tar -x $(for LIB in $ORIGINALS; do echo ".$RES/$LIB.dylib"; done)



# === Restore Apple's libraries and remove ImageIO Plus.

echo "Please type in an administrator password and press return. No letters will appear as you type."
sudo true

echo "Removing ImageIO Plus..."
for LIB in $ORIGINALS
do
	# Replace by rename: running applications have the current file mapped.
	sudo ditto ".$RES/$LIB.dylib" "$RES/.$LIB.dylib.tmp"
	sudo chown root:wheel "$RES/.$LIB.dylib.tmp"
	sudo mv -f "$RES/.$LIB.dylib.tmp" "$RES/$LIB.dylib"
done
for LIB in $ADDED
do
	sudo rm -f "$RES/$LIB.dylib"
done
sudo rm -rf "$CORETYPES/Contents/Library/ImageIOPlusTypes.bundle" /Library/Spotlight/ImageIOPlus.mdimporter
sudo rm -f /Library/LaunchAgents/Wowfunhappy.imageioplus.defaultapp.plist



# === Other housekeeping

# Launch Services keeps a database for root and for each user; re-register CoreTypes in all of them.
sudo "$LSREGISTER" -f "$CORETYPES"
dscl . -list /Users UniqueID | while read -r USERNAME USERID
do
	if [ "$USERID" -ge 501 ] 2> /dev/null
	then
		sudo -u "$USERNAME" "$LSREGISTER" -f "$CORETYPES"
		CACHE=$(sudo -u "$USERNAME" getconf DARWIN_USER_CACHE_DIR)
		sudo rm -rf "${CACHE}com.apple.IconServices/"*
	fi
done

sudo update_dyld_shared_cache

sudo pkgutil --forget Wowfunhappy.ImageIOPlus || true

echo "ImageIO Plus has been uninstalled. Your computer will now restart."
sudo shutdown -r now
