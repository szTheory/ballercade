# Pins and release identity of the web module. tools/build-web-module.sh reads
# this file, so keep one set(NAME "value") per line. The version and build ID are
# defined only here. Commit and digest pins live under cmake/ because the
# public-tree gate refuses them in the source, test, tool and docs trees.
set(BALLERCADE_WEB_LIBFUTURO_REPOSITORY "https://github.com/szTheory/libfuturo.git")
set(BALLERCADE_WEB_LIBFUTURO_TAG "v0.8.0")
set(BALLERCADE_WEB_LIBFUTURO_COMMIT "c4f30984b8abb08ca61572e2b469b3a4ebb3acd7")
set(BALLERCADE_WEB_LIBFUTURO_HEADER_SHA256 "f16f09dc75988e66e4c18f115dd97ee5127005e928872b10460a60f0d5442786")
set(BALLERCADE_WEB_EMSDK_IMAGE "emscripten/emsdk:7.0.0@sha256:6bd7aef93408b10bf7b36642cb7c91119b302f720b9ec2d20439f73cf07fe894")
set(BALLERCADE_WEB_PLATFORM "linux/amd64")
set(BALLERCADE_WEB_VERSION "1.8.0-dev")
set(BALLERCADE_WEB_BUILD_ID "web-ballercade-1.8.0-dev-v1")
