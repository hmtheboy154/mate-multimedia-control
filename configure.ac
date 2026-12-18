# Process this file with autoconf to produce a configure script.
AC_PREREQ([2.69])
AC_INIT([mate-applet-multimedia-control], [0.2], [https://github.com/hmtheboy154/mate-multimedia-control/issues])

AM_INIT_AUTOMAKE([foreign -Wall])
AM_SILENT_RULES([yes])

AC_CONFIG_HEADERS([config.h])

### Checks for programs
AC_PROG_CC
AC_PROG_SED

### Checks for libraries
PKG_CHECK_MODULES([APPLET], [
	glib-2.0 >= 2.66
	gio-2.0 >= 2.66
	gdk-pixbuf-2.0
	gtk+-3.0 >= 3.22
	libmatepanelapplet-4.0
	playerctl >= 2.0
	libsoup-3.0
])

PKG_CHECK_MODULES([X11], [gdk-x11-3.0 x11 xi], [have_x11=yes], [have_x11=no])

# Translation domain (used by the menu labels)
GETTEXT_PACKAGE=mate-applet-multimedia-control
AC_SUBST([GETTEXT_PACKAGE])
AC_DEFINE_UNQUOTED([GETTEXT_PACKAGE], ["$GETTEXT_PACKAGE"], [Gettext package])

GLIB_GSETTINGS

AC_CONFIG_FILES([Makefile src/Makefile])

AC_OUTPUT

echo
echo "Configuration complete (X11 media keys: $have_x11)."
echo
echo "Now, run make."
echo
