FROM gcr.io/oss-fuzz-base/base-builder:v1@sha256:2d90b29754ce25b5bc2c2386a15dee582749f38983ecbab8c3f27b352a67e30e
RUN apt-get update && apt-get install -y make autoconf automake libtool python3 zip
COPY . $SRC/mpich
WORKDIR $SRC/mpich
COPY .clusterfuzzlite/build.sh $SRC/
