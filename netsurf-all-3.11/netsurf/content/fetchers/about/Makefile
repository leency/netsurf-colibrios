# about fetcher sources

S_FETCHER_ABOUT := \
	about.c \
	blank.c \
	certificate.c \
	chart.c \
	choices.c \
	config.c \
	imagecache.c \
	nscolours.c \
	query.c \
	query_auth.c \
	query_fetcherror.c \
	query_privacy.c \
	query_timeout.c \
	settings.c \
	srcdoc.c \
	testament.c

# The following files depend on the testament
content/fetchers/about/testament.c: testament $(OBJROOT)/testament.h

# about:settings "Reset to defaults": the active key:value lines of the
# shipped settings.cfg, as C initialisers.
SETTINGS_DEFAULTS_CFG := frontends/$(TARGET)/res/settings.cfg

$(OBJROOT)/settings_defaults.h: $(SETTINGS_DEFAULTS_CFG) $(OBJROOT)/created
	$(VQ)echo "     GEN: $@"
	$(Q)sed -n -e 's/\r$$//' \
		-e '/^[A-Za-z_][A-Za-z0-9_]*:/{s/\\/\\\\/g;s/"/\\"/g;s/^\([^:]*\):[ 	]*\(.*\)$$/{ "\1", "\2" },/;p;}' \
		$< > $@.tmp && mv -f $@.tmp $@

content/fetchers/about/settings.c: $(OBJROOT)/settings_defaults.h
$(OBJROOT)/content_fetchers_about_settings.o: $(OBJROOT)/settings_defaults.h
