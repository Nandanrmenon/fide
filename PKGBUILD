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
  install -Dm644 "$srcdir/../dist/main.js" \
    "$pkgdir/usr/share/fide/main.js"

  install -Dm755 "$srcdir/../packaging/fide" \
    "$pkgdir/usr/bin/fide"


  install -Dm644 "$srcdir/../packaging/io.github.nahnah.Fide.desktop" \
    "$pkgdir/usr/share/applications/io.github.nahnah.Fide.desktop"
}