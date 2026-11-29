#!/bin/sh

LSREGISTER=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
CORETYPES=/System/Library/CoreServices/CoreTypes.bundle

# Launch Services keeps one database per user plus root's, and registering as one user does not
# update the others, so register for root and for every local account.
"$LSREGISTER" -f "$CORETYPES"
/usr/bin/dscl . -list /Users UniqueID | while read -r user uid
do
    [ "$uid" -ge 501 ] 2>/dev/null && /usr/bin/sudo -u "$user" "$LSREGISTER" -f "$CORETYPES"
done

# Spotlight: index existing WebP/AVIF/JPEG XL/HEIF files with the new importer. mdimport refuses to
# run as root ("will not import on behalf of root user"), and the index belongs to the volume, not
# to a user, so it runs once as the first local account (if there is none, Spotlight still uses
# the importer for new and changed files).
user=$(/usr/bin/dscl . -list /Users UniqueID | /usr/bin/awk '$2 >= 501 { print $1; exit }')
[ -n "$user" ] && /usr/bin/sudo -u "$user" /usr/bin/mdimport -r /Library/Spotlight/ImageIOPlus.mdimporter

# Finder's icon cache (one per user) keeps the blank icon it showed for these types before they had
# one, across restarts, so empty it. It is rebuilt as icons are drawn.
/usr/bin/dscl . -list /Users UniqueID | while read -r user uid
do
    if [ "$uid" -ge 501 ] 2>/dev/null
    then
        cache=$(/usr/bin/sudo -u "$user" /usr/bin/getconf DARWIN_USER_CACHE_DIR) &&
        /bin/rm -rf "${cache}com.apple.IconServices/"*
    fi
done

exit 0
