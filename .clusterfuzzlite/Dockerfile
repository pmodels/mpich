FROM gcr.io/oss-fuzz-base/base-builder:v1@sha256:2e30be41ad03cb314da9e391c1e3ffac654ea7f340835710d2fdf9cff699139a
RUN apt-get update && apt-get install -y make autoconf automake libtool python3 zip
COPY . $SRC/mpich
WORKDIR $SRC/mpich
COPY .clusterfuzzlite/build.sh $SRC/
