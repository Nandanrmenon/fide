pkgname=fide
pkgver=1.0.0
pkgrel=1
pkgdesc="Native GTK4 and Libadwaita application"
arch=('any')
url="https://github.com/yourusername/fide"
license=('ISC')

depends=(
  'gjs'
  'gtk4'
  'libadwaita'
)

makedepends=(
  'npm'
)

source=()
sha256sums=()

package() {
  install -Dm644 "$startdir/dist/main.js" \
    "$pkgdir/usr/share/fide/main.js"

  # Install assets folder recursively
  cp -r "$startdir/assets" "$pkgdir/usr/share/fide/"

  install -Dm755 "$startdir/packaging/fide" \
    "$pkgdir/usr/bin/fide"

  install -Dm644 \
    "$startdir/packaging/io.github.nahnah.Fide.desktop" \
    "$pkgdir/usr/share/applications/io.github.nahnah.Fide.desktop"

  install -Dm644 \
    "$startdir/packaging/icons/io.github.nahnah.Fide.svg" \
    "$pkgdir/usr/share/icons/hicolor/scalable/apps/io.github.nahnah.Fide.svg"
}