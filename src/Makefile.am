AM_CPPFLAGS = \
	-DMATELOCALEDIR="\"$(localedir)\"" \
	$(APPLET_CFLAGS) \
	$(X11_CFLAGS)

AM_CFLAGS = -Wall -Wextra

LDADD = $(APPLET_LIBS) $(X11_LIBS)

libexec_PROGRAMS = multimedia-control-applet

multimedia_control_applet_SOURCES = \
	main.c \
	player-entry.c player-entry.h \
	menu.c menu.h \
	media-keys.c media-keys.h \
	art.c art.h \
	settings.c settings.h \
	applet.h

gsettings_SCHEMAS = org.mate.panel.applets.multimedia-control.gschema.xml
@GSETTINGS_RULES@

appletdir       = $(datadir)/mate-panel/applets
applet_in_files = org.mate.applets.MultimediaControlApplet.mate-panel-applet.in
applet_DATA     = $(applet_in_files:.mate-panel-applet.in=.mate-panel-applet)

$(applet_DATA): $(applet_in_files) Makefile
	$(AM_V_GEN)$(SED) -e 's|@LIBEXECDIR@|$(libexecdir)|g' $< > $@.tmp && mv $@.tmp $@

servicedir       = $(datadir)/dbus-1/services
service_in_files = org.mate.panel.applet.MultimediaControlApplet.service.in
service_DATA     = $(service_in_files:.service.in=.service)

$(service_DATA): $(service_in_files) Makefile
	$(AM_V_GEN)$(SED) -e 's|@LIBEXECDIR@|$(libexecdir)|g' $< > $@.tmp && mv $@.tmp $@

EXTRA_DIST = \
	$(gsettings_SCHEMAS) \
	$(applet_in_files) \
	$(service_in_files)

CLEANFILES = \
	$(applet_DATA) \
	$(service_DATA) \
	*.gschema.valid
