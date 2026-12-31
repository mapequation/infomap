ARG ALPINE_VERSION=3.22

FROM alpine:$ALPINE_VERSION AS builder

# python3 runs scripts/build_config.py, which gives make the compiler flags.
RUN apk add --no-cache build-base python3

COPY . /infomap

WORKDIR /infomap

RUN make build-native

FROM alpine:${ALPINE_VERSION}

RUN apk add --no-cache \
        libgcc \
        libstdc++ \
        libgomp

RUN mkdir /infomap

COPY --from=builder /infomap/Infomap /infomap

VOLUME /data

WORKDIR /data

ENTRYPOINT ["/infomap/Infomap"]
CMD ["--help"]
