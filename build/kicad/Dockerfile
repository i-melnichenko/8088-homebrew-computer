FROM debian:trixie-slim
# The symbols and footprints are there because ERC and DRC compare the project with them.
RUN echo 'deb http://deb.debian.org/debian trixie-backports main' > /etc/apt/sources.list.d/backports.list \
    && apt-get update \
    && apt-get install -y --no-install-recommends -t trixie-backports kicad kicad-footprints kicad-symbols \
    && apt-get install -y --no-install-recommends zip \
    && rm -rf /var/lib/apt/lists/*
# The global library tables, KiCad on a desktop creates them at the first start.
ENV KICAD_CONFIG_HOME=/opt/kicad
RUN mkdir -p /opt/kicad/10.0 \
    && cp /usr/share/kicad/template/*-lib-table /opt/kicad/10.0/ \
    && chmod -R a+rwX /opt/kicad
ENV HOME=/tmp
COPY scripts/*.sh /scripts/
WORKDIR /work
