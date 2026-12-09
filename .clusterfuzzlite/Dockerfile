FROM gcr.io/oss-fuzz-base/base-builder:v1
RUN apt-get update && apt-get install -y make autoconf automake libtool python3 zip
COPY . $SRC/mpich
WORKDIR $SRC/mpich
COPY .clusterfuzzlite/build.sh $SRC/
