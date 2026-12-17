# JavaScriptCore, one of the three browser engines the legacy Date.parse
# grammar is measured against. Its date parser is its own.
#
# Built here, because there is no official image: the shell comes from Debian's
# WebKitGTK package. The base is pinned by digest; an apt install is not pinned
# by that, so the version check in oracle_env.py is what notices a package that
# has moved.

FROM docker.io/library/debian@sha256:7792b1f7702a86946cd518db72b6a407302c3e9bc1635634368b878189e8221c

RUN apt-get update \
 && apt-get install -y --no-install-recommends libjavascriptcoregtk-bin \
 && rm -rf /var/lib/apt/lists/*

# What oracle_env.py asks, to hold the image to the version IMAGES records.
COPY engine-version /usr/local/bin/engine-version

ENTRYPOINT []
CMD ["engine-version"]
