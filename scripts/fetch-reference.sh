#!/usr/bin/env bash
# Re-fetch the third-party reference corpus into reference/.
#
# Everything this script writes is gitignored except reference/README.md, which
# is hand-maintained. Run it once per machine; after that reference/ is local
# state and needs no maintenance.
#
#   ./scripts/fetch-reference.sh
#
# Verified 2026-10-04. Sources are Apache-2.0 (ASF Wave whitepapers, fetched
# from svn.apache.org) and the respective upstream specs for XMPP/Matrix.
# Do not commit the fetched copies; do not link against them in code.

set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ref="${here}/reference"

mkdir -p "${ref}/wave-specs" "${ref}/xmpp" "${ref}/matrix" "${ref}/blog"

fetch() {
    local url="$1" out="$2" code
    code=$(curl -sL --max-time 60 -o "${ref}/${out}" -w "%{http_code}" "$url")
    if [[ "${code}" != "200" ]]; then
        printf 'FAIL %s  %s\n' "${code}" "${out}" >&2
        rm -f "${ref}/${out}"
        return 1
    fi
    printf 'ok   %s  %s\n' "$(wc -c <"${ref}/${out}")" "${out}"
}

echo "== Google Wave whitepapers (ASF, Apache-2.0) =="
W=https://svn.apache.org/repos/asf/incubator/wave/whitepapers
fetch "${W}/conversation/convspec.rst"                  wave-specs/convspec.rst
fetch "${W}/federation/wavespec.rst"                    wave-specs/wavespec.rst
fetch "${W}/federation/waveschema.rnc"                  wave-specs/waveschema.rnc
fetch "${W}/client-server-protocol/client-server-protocol.rst" wave-specs/client-server-protocol.rst
fetch "${W}/operational-transform/operational-transform.rst"   wave-specs/operational-transform.rst
fetch "${W}/access-control/access-control.rst"          wave-specs/access-control.rst
fetch "${W}/attachments/attachments.rst"                wave-specs/attachments.rst
fetch "${W}/google-wave-architecture/google-wave-architecture.rst" wave-specs/google-wave-architecture.rst
fetch "${W}/waveid/waveidspec.rst"                      wave-specs/waveidspec.rst
fetch "${W}/conversation/convspec.html"                 wave-specs/convspec.html
fetch "${W}/federation/wavespec.html"                   wave-specs/wavespec.html
fetch "https://cwiki.apache.org/confluence/display/WAVE/FAQ"                    wave-specs/faq.html
fetch "https://cwiki.apache.org/confluence/display/WAVE/Wave%20Model%20Code%20Walk" wave-specs/model-code-walk.html

echo "== XMPP =="
fetch "https://xmpp.org/extensions/xep-0060.html" xmpp/xep-0060-pubsub.html
fetch "https://xmpp.org/extensions/xep-0313.html" xmpp/xep-0313-mam.html
fetch "https://xmpp.org/extensions/xep-0198.html" xmpp/xep-0198-stream-management.html
fetch "https://xmpp.org/extensions/xep-0334.html" xmpp/xep-0334-smacks.html
fetch "https://xmpp.org/extensions/xep-0045.html" xmpp/xep-0045-muc.html

echo "== Matrix (secondary option; see ROADMAP stage 7) =="
fetch "https://spec.matrix.org/unstable/client-server-api/" matrix/matrix-client-server-api.html
fetch "https://spec.matrix.org/unstable/"                    matrix/matrix-spec-index.html

echo "== Google blog posts =="
fetch "https://australia.googleblog.com/2009/05/went-walkabout-brought-back-google-wave.html" blog/google-2009-launch.html
fetch "https://googleblog.blogspot.com/2010/08/update-on-google-wave.html"                 blog/google-2010-shutdown.html

echo
echo "Done. Annotated index: reference/README.md"