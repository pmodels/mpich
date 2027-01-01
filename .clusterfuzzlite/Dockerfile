FROM gcr.io/oss-fuzz-base/base-builder:v1@sha256:a8afac76d8d4c0a9df880108400a35421ba02a94fe6fe8bd6a11ce17bad5600f
RUN apt-get update && apt-get install -y make autoconf automake libtool python3 zip
COPY . $SRC/mpich
WORKDIR $SRC/mpich
COPY .clusterfuzzlite/build.sh $SRC/
