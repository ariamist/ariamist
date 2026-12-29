if [ "$1" = 1 ] && [ ! -e /run/ostree-booted ]; then
  sh /usr/share/ariamist/install.sh --package dnf ||
    echo 'Ariamist installed, but DNF repository setup failed.' >&2
fi
