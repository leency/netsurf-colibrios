/* ---- Intl (English, minimal) --------------------------------------- *
 *
 * QuickJS is built without Intl, and pages do not fall over when it is
 * missing -- they check for it and quietly skip whatever they wanted to
 * format. <relative-time> (Gitea, GitHub) is the visible case: with no
 * Intl every commit date stays the raw "2026-07-30 02:34:26 +00:00" the
 * server emitted, and nothing is logged because the element's own guard
 * (`typeof Intl > 'u' || !Intl.DateTimeFormat`) took the silent path.
 *
 * No ICU behind it: names are English unless a language has a table
 * below (es, ru), a timeZone is honoured only as UTC or a fixed offset
 * (an IANA name falls back to the local clock), and no attempt at the
 * resolution machinery. What IS locale-aware is the shape of a numeric
 * date and the clock -- d/m/y vs m/d/y, 12 vs 24 hours -- because pages
 * read that back: Highcharts formats in 'es' and splits the string to
 * get calendar parts, and an en-US answer there turned 2 September into
 * 9 February and a 1 ms tick walk into a 129 s watchdog kill
 * (speedtest.net/results, 2026-09-02; tools/hcticks.mjs). An
 * approximate date still beats a raw timestamp; anything genuinely
 * locale-sensitive should still feature-detect. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (typeof global.Intl === 'object' && global.Intl !== null &&
      typeof global.Intl.DateTimeFormat === 'function') {
    return;
  }

  /* Calendar names. English is the fallback for every language without
   * a table. Spanish is here because Highcharts reads its OWN output
   * back in 'es' -- narrow weekdays DLMXJVS, d/m/y, 24-hour clock -- to
   * split a timestamp into calendar parts (tools/hcticks.mjs); with the
   * en-US answer it rebuilt 2 September as 9 February and walked a
   * datetime axis from there in 1 ms steps until the JS watchdog killed
   * it, 129 s into speedtest.net/results (2026-09-02). Russian is what
   * the port's owner reads. */
  var NAMES = {
    en: {
      month: {
        long: ['January', 'February', 'March', 'April', 'May', 'June',
               'July', 'August', 'September', 'October', 'November',
               'December'],
        short: ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug',
                'Sep', 'Oct', 'Nov', 'Dec'],
        narrow: ['J', 'F', 'M', 'A', 'M', 'J', 'J', 'A', 'S', 'O', 'N',
                 'D']
      },
      weekday: {
        long: ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday',
               'Friday', 'Saturday'],
        short: ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'],
        narrow: ['S', 'M', 'T', 'W', 'T', 'F', 'S']
      },
      period: ['AM', 'PM']
    },
    es: {
      month: {
        long: ['enero', 'febrero', 'marzo', 'abril', 'mayo', 'junio',
               'julio', 'agosto', 'septiembre', 'octubre', 'noviembre',
               'diciembre'],
        short: ['ene', 'feb', 'mar', 'abr', 'may', 'jun', 'jul', 'ago',
                'sept', 'oct', 'nov', 'dic'],
        narrow: ['E', 'F', 'M', 'A', 'M', 'J', 'J', 'A', 'S', 'O', 'N',
                 'D']
      },
      weekday: {
        long: ['domingo', 'lunes', 'martes', 'miércoles', 'jueves',
               'viernes', 'sábado'],
        short: ['dom', 'lun', 'mar', 'mié', 'jue', 'vie', 'sáb'],
        narrow: ['D', 'L', 'M', 'X', 'J', 'V', 'S']
      },
      period: ['a. m.', 'p. m.']
    },
    ru: {
      month: {
        /* Standalone (nominative) and in-a-date (genitive) forms. */
        long: ['январь',
               'февраль',
               'март',
               'апрель',
               'май', 'июнь',
               'июль',
               'август',
               'сентябрь',
               'октябрь',
               'ноябрь',
               'декабрь'],
        longOf: ['января',
                 'февраля',
                 'марта',
                 'апреля',
                 'мая', 'июня',
                 'июля',
                 'августа',
                 'сентября',
                 'октября',
                 'ноября',
                 'декабря'],
        short: ['янв.', 'февр.',
                'мар.', 'апр.',
                'мая', 'июн.',
                'июл.', 'авг.',
                'сент.', 'окт.',
                'нояб.', 'дек.'],
        narrow: ['Я', 'Ф', 'М', 'А', 'М',
                 'И', 'И', 'А', 'С', 'О',
                 'Н', 'Д']
      },
      weekday: {
        long: ['воскресенье',
               'понедельник',
               'вторник',
               'среда',
               'четверг',
               'пятница',
               'суббота'],
        short: ['вс', 'пн', 'вт',
                'ср', 'чт', 'пт',
                'сб'],
        narrow: ['В', 'П', 'В', 'С', 'Ч',
                 'П', 'С']
      },
      period: ['AM', 'PM']
    }
  };

  /* The shape of an all-numeric date and the clock, by locale: field
   * order, separator, whether day and month are zero-padded, and the
   * default hour cycle. CLDR has a pattern per locale; these are the
   * two axes a page needs to read its own output back (order, 12/24 h)
   * plus what makes the common locales look right. Region entries win
   * over the bare language; anything unlisted is d/m/y, 24-hour, which
   * is most of the world. */
  var DATE_SHAPES = {
    'en':    ['mdy', '/', false, 'h12'],
    'en-GB': ['dmy', '/', true,  'h23'],
    'en-IE': ['dmy', '/', true,  'h23'],
    'en-AU': ['dmy', '/', true,  'h12'],
    'en-NZ': ['dmy', '/', true,  'h12'],
    'en-IN': ['dmy', '/', false, 'h12'],
    'en-CA': ['ymd', '-', true,  'h12'],
    'en-ZA': ['ymd', '/', true,  'h23'],
    'es':    ['dmy', '/', false, 'h23'],
    'es-MX': ['dmy', '/', false, 'h12'],
    'es-US': ['dmy', '/', false, 'h12'],
    'it':    ['dmy', '/', false, 'h23'],
    'el':    ['dmy', '/', false, 'h23'],
    'ca':    ['dmy', '/', false, 'h23'],
    'fr':    ['dmy', '/', true,  'h23'],
    'pt':    ['dmy', '/', true,  'h23'],
    'vi':    ['dmy', '/', false, 'h23'],
    'id':    ['dmy', '/', false, 'h23'],
    'de':    ['dmy', '.', false, 'h23'],
    'cs':    ['dmy', '.', false, 'h23'],
    'sk':    ['dmy', '.', false, 'h23'],
    'fi':    ['dmy', '.', false, 'h23'],
    'nb':    ['dmy', '.', false, 'h23'],
    'nn':    ['dmy', '.', false, 'h23'],
    'da':    ['dmy', '.', false, 'h23'],
    'et':    ['dmy', '.', false, 'h23'],
    'ru':    ['dmy', '.', true,  'h23'],
    'uk':    ['dmy', '.', true,  'h23'],
    'be':    ['dmy', '.', true,  'h23'],
    'bg':    ['dmy', '.', true,  'h23'],
    'tr':    ['dmy', '.', true,  'h23'],
    'ro':    ['dmy', '.', true,  'h23'],
    'pl':    ['dmy', '.', true,  'h23'],
    'sr':    ['dmy', '.', true,  'h23'],
    'kk':    ['dmy', '.', true,  'h23'],
    'nl':    ['dmy', '-', false, 'h23'],
    'ja':    ['ymd', '/', false, 'h23'],
    'zh':    ['ymd', '/', false, 'h23'],
    'ko':    ['ymd', '.', false, 'h12'],
    'hu':    ['ymd', '.', true,  'h23'],
    'sv':    ['ymd', '-', true,  'h23'],
    'lt':    ['ymd', '-', true,  'h23'],
    'hi':    ['dmy', '/', false, 'h12'],
    'ar':    ['dmy', '/', false, 'h12']
  };
  var DATE_SHAPE_DEFAULT = ['dmy', '/', false, 'h23'];

  var DATE_FIELDS = ['weekday', 'year', 'month', 'day',
                     'hour', 'minute', 'second', 'fractionalSecondDigits',
                     'timeZoneName'];

  function pad2(n) {
    return (n < 10 ? '0' : '') + n;
  }

  /* 'numeric' prints as-is, '2-digit' is zero-padded. */
  function digits(value, style) {
    return style === '2-digit' ? pad2(value) : String(value);
  }

  function toDate(value) {
    if (value === undefined) {
      return new Date();
    }
    return (value instanceof Date) ? value : new Date(value);
  }

  /* First tag of a locale argument, as {language, region, tag}. */
  function localeOf(locales) {
    var tag = locales;
    var parts, i, p, language, region;

    if (tag && typeof tag !== 'string' && typeof tag.length === 'number') {
      tag = tag[0];
    }
    tag = String((tag && tag.baseName) || tag || 'en-US')
            .replace(/_/g, '-');
    parts = tag.split('-');
    language = parts[0].toLowerCase();
    for (i = 1; i < parts.length; i++) {
      p = parts[i];
      if (p.length === 2 || (p.length === 3 && /^\d+$/.test(p))) {
        region = p.toUpperCase();
        break;
      }
      if (p.length !== 4) {
        break;
      }
    }
    return {
      language: language,
      region: region,
      tag: language + (region ? '-' + region : '')
    };
  }

  /* A timeZone option as a fixed offset in minutes east of UTC, or null
   * for "use the local clock" -- which is what an IANA name has to fall
   * back to here, there being no zone database in the port. Etc/GMT+3
   * is three hours WEST, as POSIX has it. */
  function zoneOffset(name) {
    var m;

    if (name === undefined || name === null) {
      return null;
    }
    name = String(name);
    if (/^(UTC|GMT|Etc\/UTC|Etc\/GMT|Etc\/GMT0|Etc\/Universal|Etc\/Zulu|Universal|Zulu|UTC0|GMT0|Z)$/i.test(name)) {
      return 0;
    }
    m = /^Etc\/GMT([+-])(\d{1,2})$/i.exec(name);
    if (m) {
      return (m[1] === '+' ? -60 : 60) * Number(m[2]);
    }
    m = /^([+-])(\d\d):?(\d\d)$/.exec(name);
    if (m) {
      return (m[1] === '+' ? 1 : -1) * (Number(m[2]) * 60 + Number(m[3]));
    }
    return null;
  }

  /* The zone a formatter with no timeZone option reports: the local
   * clock's, named. With no zone database the name can only be the
   * fixed-offset one, "Etc/GMT-3" for UTC+3 (POSIX signs), but that at
   * least agrees with Date -- "UTC" beside a getTimezoneOffset() of -180
   * is a contradiction no browser shows. */
  function localZoneName() {
    var east = -new Date().getTimezoneOffset();

    if (east === 0) {
      return 'UTC';
    }
    if (east % 60 !== 0) {
      return 'UTC';
    }
    return 'Etc/GMT' + (east > 0 ? '-' : '+') + Math.abs(east / 60);
  }

  function DateTimeFormat(locales, options) {
    if (!(this instanceof DateTimeFormat)) {
      return new DateTimeFormat(locales, options);
    }

    var opts = options || {};
    var requested = false;
    var loc = localeOf(locales);
    var shape = DATE_SHAPES[loc.tag] || DATE_SHAPES[loc.language] ||
                DATE_SHAPE_DEFAULT;
    var i;

    for (i = 0; i < DATE_FIELDS.length; i++) {
      if (opts[DATE_FIELDS[i]] !== undefined &&
          opts[DATE_FIELDS[i]] !== null) {
        requested = true;
      }
    }

    /* dateStyle/timeStyle are exclusive with the individual components,
     * and mixing them is a TypeError -- which is not pedantry here:
     * @formatjs/intl-datetimeformat's shouldPolyfill() uses exactly that
     * throw as its probe, and an implementation that quietly accepts the
     * combination is judged broken. olx.ua then downloads and runs the
     * full formatjs polyfill plus its locale data, which cost 13s of
     * interpreter time per drain. */
    if ((opts.dateStyle !== undefined || opts.timeStyle !== undefined) &&
        requested) {
      throw new TypeError('Invalid option: dateStyle and timeStyle ' +
                          'cannot be mixed with date-time components');
    }

    this._locale = loc;
    this._names = NAMES[loc.language] || NAMES.en;
    this._shape = shape;
    this._dateStyle = opts.dateStyle;
    this._timeStyle = opts.timeStyle;
    this._timeZone = opts.timeZone === undefined ? undefined :
                       String(opts.timeZone);
    this._offset = zoneOffset(opts.timeZone);

    this._opt = {
      weekday: opts.weekday,
      year: opts.year,
      month: opts.month,
      day: opts.day,
      hour: opts.hour,
      minute: opts.minute,
      second: opts.second,
      fractionalSecondDigits: opts.fractionalSecondDigits,
      timeZoneName: opts.timeZoneName,
      /* hour12 is the older spelling of the same choice; the locale
       * decides when neither is given -- en-US is 12-hour, es/ru/de and
       * most of the rest 24-hour. */
      hourCycle: opts.hourCycle ||
                 (opts.hour12 === true ? 'h12' :
                  opts.hour12 === false ? 'h23' : shape[3])
    };

    if (this._dateStyle !== undefined) {
      if (this._dateStyle === 'full') {
        this._opt.weekday = 'long';
      }
      this._opt.month = (this._dateStyle === 'full' ||
                         this._dateStyle === 'long') ? 'long' :
                        (this._dateStyle === 'medium') ? 'short' :
                                                         'numeric';
      this._opt.day = 'numeric';
      this._opt.year = (this._dateStyle === 'short') ? '2-digit' :
                                                       'numeric';
      requested = true;
    }

    if (this._timeStyle !== undefined) {
      this._opt.hour = 'numeric';
      this._opt.minute = 'numeric';
      if (this._timeStyle !== 'short') {
        this._opt.second = 'numeric';
      }
      requested = true;
    }

    /* Nothing asked for, or only a zone name: the default is the
     * numeric date ("1/1/1970, GMT" is what Highcharts parses its
     * timezone offset out of). */
    if (!requested || (!this._opt.weekday && !this._opt.year &&
                       !this._opt.month && !this._opt.day &&
                       !this._opt.hour && !this._opt.minute &&
                       !this._opt.second &&
                       this._opt.fractionalSecondDigits === undefined)) {
      this._opt.year = 'numeric';
      this._opt.month = 'numeric';
      this._opt.day = 'numeric';
    }
  }

  DateTimeFormat.prototype.resolvedOptions = function () {
    return {
      locale: this._locale.tag,
      calendar: 'gregory',
      numberingSystem: 'latn',
      timeZone: this._timeZone === undefined ? localZoneName() :
                this._timeZone,
      dateStyle: this._dateStyle,
      timeStyle: this._timeStyle,
      weekday: this._opt.weekday,
      year: this._opt.year,
      month: this._opt.month,
      day: this._opt.day,
      hour: this._opt.hour,
      minute: this._opt.minute,
      second: this._opt.second,
      fractionalSecondDigits: this._opt.fractionalSecondDigits,
      timeZoneName: this._opt.timeZoneName,
      hourCycle: this._opt.hourCycle,
      hour12: this._opt.hourCycle === 'h11' ||
              this._opt.hourCycle === 'h12'
    };
  };

  /* The calendar fields of a date in the formatter's zone: a fixed
   * offset is applied by hand and read back through the UTC getters;
   * anything else is the local clock. */
  DateTimeFormat.prototype._fields = function (d) {
    var off = this._offset;
    var s;

    if (off === null) {
      return {
        year: d.getFullYear(), month: d.getMonth(), day: d.getDate(),
        weekday: d.getDay(), hour: d.getHours(),
        minute: d.getMinutes(), second: d.getSeconds(),
        ms: d.getMilliseconds(), offset: -d.getTimezoneOffset()
      };
    }
    s = new Date(d.getTime() + off * 60000);
    return {
      year: s.getUTCFullYear(), month: s.getUTCMonth(),
      day: s.getUTCDate(), weekday: s.getUTCDay(),
      hour: s.getUTCHours(), minute: s.getUTCMinutes(),
      second: s.getUTCSeconds(), ms: s.getUTCMilliseconds(),
      offset: off
    };
  };

  DateTimeFormat.prototype._zoneName = function (offset) {
    var style = this._opt.timeZoneName;
    var isUTC = this._offset === 0 &&
                /UTC|Universal|Zulu|^Z$/i.test(this._timeZone || '');
    var sign = offset < 0 ? '-' : '+';
    var abs = Math.abs(offset);
    var h = Math.floor(abs / 60);
    var m = abs % 60;

    if (style === 'long') {
      if (isUTC) {
        return 'Coordinated Universal Time';
      }
      style = 'longOffset';
    }
    if (style === 'longOffset') {
      return 'GMT' + (offset ? sign + pad2(h) + ':' + pad2(m) : '');
    }
    /* short, shortOffset, shortGeneric, longGeneric */
    if (isUTC && style !== 'shortOffset') {
      return 'UTC';
    }
    return 'GMT' + (offset ? sign + h + (m ? ':' + pad2(m) : '') : '');
  };

  DateTimeFormat.prototype.formatToParts = function (value) {
    var d = toDate(value);
    var o = this._opt;
    var f = this._fields(d);
    var names = this._names;
    var lang = this._locale.language;
    var shape = this._shape;
    var parts = [];
    var textualMonth = o.month === 'long' || o.month === 'short' ||
                       o.month === 'narrow';
    var hasDate = false;
    var hasTime = o.hour || o.minute || o.second ||
                  o.fractionalSecondDigits !== undefined;
    var order, sep, i, c, first, hour, monthName, frac;

    function push(type, text) {
      parts.push({ type: type, value: text });
    }

    if (o.weekday) {
      push('weekday', (names.weekday[o.weekday] ||
                       names.weekday.short)[f.weekday]);
      hasDate = true;
    }

    if (textualMonth) {
      monthName = names.month[o.month][f.month];
      if (hasDate) {
        push('literal', ', ');
      }
      if (lang === 'en') {
        /* "Wednesday, September 2, 2026" */
        push('month', monthName);
        if (o.day) {
          push('literal', ' ');
          push('day', digits(f.day, o.day));
        }
        if (o.year) {
          push('literal', o.day ? ', ' : ' ');
          push('year', digits(f.year, o.year));
        }
      } else if (lang === 'es') {
        /* "miércoles, 2 de septiembre de 2026" */
        if (o.day) {
          push('day', digits(f.day, o.day));
          push('literal', o.month === 'long' ? ' de ' : ' ');
        }
        push('month', monthName);
        if (o.year) {
          push('literal', o.month === 'long' ? ' de ' : ' ');
          push('year', digits(f.year, o.year));
        }
      } else if (lang === 'ru') {
        /* "среда, 2 сентября 2026 г." */
        if (o.day) {
          push('day', digits(f.day, o.day));
          push('literal', ' ');
          if (o.month === 'long') {
            monthName = names.month.longOf[f.month];
          }
        }
        push('month', monthName);
        if (o.year) {
          push('literal', ' ');
          push('year', digits(f.year, o.year));
          push('literal', ' г.');
        }
      } else {
        /* "Wednesday, 2 September 2026" */
        if (o.day) {
          push('day', digits(f.day, o.day));
          push('literal', ' ');
        }
        push('month', monthName);
        if (o.year) {
          push('literal', ' ');
          push('year', digits(f.year, o.year));
        }
      }
      hasDate = true;
    } else if (o.month || o.day || o.year) {
      /* "9/2/2026" in en-US, "2/9/2026" in es, "02.09.2026" in ru */
      if (hasDate) {
        push('literal', ', ');
      }
      order = shape[0];
      sep = shape[1];
      first = true;
      for (i = 0; i < order.length; i++) {
        c = order.charAt(i);
        if (c === 'y' && o.year) {
          if (!first) {
            push('literal', sep);
          }
          push('year', digits(f.year, o.year));
          first = false;
        } else if (c === 'm' && o.month) {
          if (!first) {
            push('literal', sep);
          }
          push('month', (shape[2] && o.month === 'numeric') ?
                          pad2(f.month + 1) : digits(f.month + 1, o.month));
          first = false;
        } else if (c === 'd' && o.day) {
          if (!first) {
            push('literal', sep);
          }
          push('day', (shape[2] && o.day === 'numeric') ?
                        pad2(f.day) : digits(f.day, o.day));
          first = false;
        }
      }
      hasDate = true;
    }

    if (hasTime) {
      if (hasDate) {
        push('literal', (lang === 'ja' || lang === 'zh') ? ' ' : ', ');
      }
      if (o.hour) {
        hour = f.hour;
        if (o.hourCycle === 'h11' || o.hourCycle === 'h12') {
          hour = hour % 12;
          if (o.hourCycle === 'h12' && hour === 0) {
            hour = 12;
          }
        } else if (o.hourCycle === 'h24' && hour === 0) {
          hour = 24;
        }
        push('hour', digits(hour, o.hour));
      }
      if (o.minute) {
        if (o.hour) {
          push('literal', ':');
        }
        /* A bare minute is numeric, but next to an hour or a second it
         * is always padded -- "2:04 AM", never "2:4 AM". */
        push('minute', (o.hour || o.second) ? pad2(f.minute) :
                                digits(f.minute, o.minute));
      }
      if (o.second) {
        if (o.hour || o.minute) {
          push('literal', ':');
        }
        push('second', (o.hour || o.minute) ? pad2(f.second) :
                                digits(f.second, o.second));
      }
      if (o.fractionalSecondDigits !== undefined) {
        frac = ('00' + f.ms).slice(-3)
                 .substring(0, Math.min(3, Math.max(1,
                     Number(o.fractionalSecondDigits) || 1)));
        if (o.second || o.minute || o.hour) {
          push('literal', '.');
        }
        push('fractionalSecond', frac);
      }
      if (o.hour && (o.hourCycle === 'h11' || o.hourCycle === 'h12')) {
        push('literal', ' ');
        push('dayPeriod', names.period[f.hour < 12 ? 0 : 1]);
      }
    }

    if (o.timeZoneName) {
      push('literal', hasTime ? ' ' : ', ');
      push('timeZoneName', this._zoneName(f.offset));
    }

    return parts;
  };

  DateTimeFormat.prototype.format = function (value) {
    var parts = this.formatToParts(value);
    var out = '';
    var i;

    for (i = 0; i < parts.length; i++) {
      out += parts[i].value;
    }
    return out;
  };

  /* formatRange: its mere presence on the prototype is half of what
   * shouldPolyfill() looks at. */
  DateTimeFormat.prototype.formatRangeToParts = function (start, end) {
    var a = this.formatToParts(start);
    var b = this.formatToParts(end);
    var out = [];
    var i;

    for (i = 0; i < a.length; i++) {
      out.push({ type: a[i].type, value: a[i].value,
                 source: 'startRange' });
    }
    out.push({ type: 'literal', value: ' – ', source: 'shared' });
    for (i = 0; i < b.length; i++) {
      out.push({ type: b[i].type, value: b[i].value, source: 'endRange' });
    }
    return out;
  };

  DateTimeFormat.prototype.formatRange = function (start, end) {
    var parts = this.formatRangeToParts(start, end);
    var out = '';
    var i;

    for (i = 0; i < parts.length; i++) {
      out += parts[i].value;
    }
    return out;
  };

  /* RelativeTimeFormat. `numeric: 'auto'` is the mode that produces
   * "yesterday" rather than "1 day ago", and it is the one every
   * timestamp element asks for. */
  var RTF_NAMES = {
    long: {
      second: ['second', 'seconds'], minute: ['minute', 'minutes'],
      hour: ['hour', 'hours'], day: ['day', 'days'],
      week: ['week', 'weeks'], month: ['month', 'months'],
      quarter: ['quarter', 'quarters'], year: ['year', 'years']
    },
    short: {
      second: ['sec.', 'sec.'], minute: ['min.', 'min.'],
      hour: ['hr.', 'hr.'], day: ['day', 'days'],
      week: ['wk.', 'wk.'], month: ['mo.', 'mo.'],
      quarter: ['qtr.', 'qtr.'], year: ['yr.', 'yr.']
    }
  };
  RTF_NAMES.narrow = RTF_NAMES.short;

  var RTF_AUTO = {
    second: { '0': 'now' },
    minute: { },
    hour: { },
    day: { '-1': 'yesterday', '0': 'today', '1': 'tomorrow' },
    week: { '-1': 'last week', '0': 'this week', '1': 'next week' },
    month: { '-1': 'last month', '0': 'this month', '1': 'next month' },
    quarter: { '-1': 'last quarter', '0': 'this quarter',
               '1': 'next quarter' },
    year: { '-1': 'last year', '0': 'this year', '1': 'next year' }
  };

  function RelativeTimeFormat(locales, options) {
    if (!(this instanceof RelativeTimeFormat)) {
      return new RelativeTimeFormat(locales, options);
    }
    var opts = options || {};

    this._numeric = opts.numeric || 'always';
    this._style = RTF_NAMES[opts.style] ? opts.style : 'long';
  }

  RelativeTimeFormat.prototype.resolvedOptions = function () {
    return {
      locale: 'en-US',
      numberingSystem: 'latn',
      numeric: this._numeric,
      style: this._style
    };
  };

  RelativeTimeFormat.prototype.format = function (value, unit) {
    /* The spec takes both "day" and "days". */
    var u = String(unit).replace(/s$/, '');
    var v = Number(value);
    var names = RTF_NAMES[this._style][u];
    var magnitude, word;

    if (names === undefined) {
      return String(value) + ' ' + String(unit);
    }

    if (this._numeric === 'auto' && RTF_AUTO[u] !== undefined &&
        RTF_AUTO[u][String(v)] !== undefined) {
      return RTF_AUTO[u][String(v)];
    }

    magnitude = Math.abs(v);
    word = names[magnitude === 1 ? 0 : 1];

    return (v < 0) ? magnitude + ' ' + word + ' ago' :
                     'in ' + magnitude + ' ' + word;
  };

  RelativeTimeFormat.prototype.formatToParts = function (value, unit) {
    return [{ type: 'literal', value: this.format(value, unit) }];
  };

  /* NumberFormat.
   *
   * Grouping and a fraction-digit clamp is most of what pages ask a
   * number formatter for -- but it is not what decides whether they USE
   * it. @formatjs/intl-numberformat probes the ES2020 and the ES2023
   * corners of the API first, and one missing corner costs far more than
   * the corner is worth: olx.ua fails `supportsES2023()` (compact
   * notation + significant digits + roundingPriority, `format(1e8)` must
   * be "100.00M"), and pays with `match()` from
   * @formatjs/intl-localematcher over its 568 supported locales -- 37.9s
   * of interpreter time in the 2026-09-01 log, before it even downloads
   * the polyfill and its locale data and routes every price through it.
   *
   * So compact, significant digits and roundingPriority live here now.
   * And once the probes pass, THIS formatter is what such a page renders
   * its numbers with -- which is why the separators, currency symbols and
   * compact suffixes below are per-locale instead of the en-US ones this
   * file used to hand everybody.
   */
  var NF_SEP_DEFAULT = { group: ',', decimal: '.', min2: false };

  /* Three shapes differ from en: a space group with a comma decimal
   * (eastern and northern Europe), the same with the narrow space French
   * uses, and a dot group with a comma decimal (the German/Iberian/
   * Italian family). `min2` is CLDR's minimumGroupingDigits=2 -- those
   * locales write 1234 ungrouped and only group from five digits up.
   * The split is read off ICU, one entry per group it actually makes. */
  var NF_SEP = (function () {
    var map = {};
    var shapes = [
      [{ group: '\u00a0', decimal: ',', min2: false },
       ['uk', 'ru', 'kk', 'cs', 'sk', 'lt', 'fi', 'sv', 'nb', 'nn',
        'no', 'uz']],
      [{ group: '\u00a0', decimal: ',', min2: true },
       ['be', 'pl', 'hu', 'lv', 'et', 'bg', 'sq']],
      [{ group: '\u202f', decimal: ',', min2: false }, ['fr']],
      [{ group: '.', decimal: ',', min2: false },
       ['de', 'pt', 'nl', 'tr', 'el', 'da', 'id', 'vi', 'is', 'ca',
        'ro', 'hr', 'sr', 'mk']],
      [{ group: '.', decimal: ',', min2: true }, ['es', 'it', 'sl']]
    ];
    var i, j;

    for (i = 0; i < shapes.length; i++) {
      for (j = 0; j < shapes[i][1].length; j++) {
        map[shapes[i][1][j]] = shapes[i][0];
      }
    }
    return map;
  })();

  var NF_CURRENCY_SYMBOL = {
    UAH: '\u20b4', USD: '$', EUR: '\u20ac', GBP: '\u00a3', PLN: 'z\u0142',
    RUB: '\u20bd', KZT: '\u20b8', TRY: '\u20ba', CZK: 'K\u010d',
    HUF: 'Ft', RON: 'lei', BGN: '\u043b\u0432', JPY: '\u00a5',
    CNY: '\u00a5', INR: '\u20b9', BRL: 'R$', CHF: 'CHF', CAD: 'CA$',
    AUD: 'A$'
  };

  var NF_COMPACT_EN = {
    short: ['', 'K', 'M', 'B', 'T'],
    long: ['', ' thousand', ' million', ' billion', ' trillion']
  };
  var NF_COMPACT_UK = {
    short: ['', '\u00a0\u0442\u0438\u0441.', '\u00a0\u043c\u043b\u043d',
            '\u00a0\u043c\u043b\u0440\u0434', '\u00a0\u0442\u0440\u043b\u043d'],
    long: ['', '\u00a0\u0442\u0438\u0441\u044f\u0447\u0430',
           '\u00a0\u043c\u0456\u043b\u044c\u0439\u043e\u043d',
           '\u00a0\u043c\u0456\u043b\u044c\u044f\u0440\u0434',
           '\u00a0\u0442\u0440\u0438\u043b\u044c\u0439\u043e\u043d']
  };
  var NF_COMPACT_RU = {
    short: ['', '\u00a0\u0442\u044b\u0441.', '\u00a0\u043c\u043b\u043d',
            '\u00a0\u043c\u043b\u0440\u0434', '\u00a0\u0442\u0440\u043b\u043d'],
    long: ['', '\u00a0\u0442\u044b\u0441\u044f\u0447\u0430',
           '\u00a0\u043c\u0438\u043b\u043b\u0438\u043e\u043d',
           '\u00a0\u043c\u0438\u043b\u043b\u0438\u0430\u0440\u0434',
           '\u00a0\u0442\u0440\u0438\u043b\u043b\u0438\u043e\u043d']
  };
  var NF_COMPACT = { en: NF_COMPACT_EN, uk: NF_COMPACT_UK, ru: NF_COMPACT_RU };

  /* The tag a formatter was asked for. Anything unusable answers en-US,
   * which is also what this file formatted everything as before. */
  function nf_first_locale(locales) {
    var tag = locales;

    if (tag && typeof tag !== 'string' && tag.length) {
      tag = tag[0];
    }
    if (tag && typeof tag === 'object') {
      tag = tag.baseName || tag.toString();
    }
    return (typeof tag === 'string' && tag) ? tag : 'en-US';
  }

  function NumberFormat(locales, options) {
    if (!(this instanceof NumberFormat)) {
      return new NumberFormat(locales, options);
    }
    var opts = options || {};
    var tag = nf_first_locale(locales);

    this._locale = tag;
    this._lang = tag.toLowerCase().replace(/_/g, '-').split('-')[0];
    this._sep = NF_SEP[this._lang] || NF_SEP_DEFAULT;

    this._min = opts.minimumFractionDigits;
    this._max = opts.maximumFractionDigits;
    this._minsig = opts.minimumSignificantDigits;
    this._maxsig = opts.maximumSignificantDigits;
    this._priority = opts.roundingPriority || 'auto';
    this._group = opts.useGrouping !== false && opts.useGrouping !== 'never';
    this._notation = opts.notation || 'standard';
    this._compact = opts.compactDisplay || 'short';
    this._style = opts.style || 'decimal';
    this._unit = opts.unit;
    this._unitDisplay = opts.unitDisplay || 'short';
    this._currency = opts.currency;
    this._currencyDisplay = opts.currencyDisplay || 'symbol';
    this._sign = opts.signDisplay || 'auto';

    /* Feature detection, caught in the act. Both shapes below exist only
     * as @formatjs's probes -- nothing renders a scientific bit count or
     * a compact figure with morePrecision -- so seeing one means a page
     * is deciding right now whether to download a NumberFormat polyfill
     * and route every number through it. What it got is the only thing
     * that explains the decision, and it is one line in the log instead
     * of a rebuild ([[netsurf-olx-intl-adblock]] has cost this twice). */
    this._probe = (this._style === 'unit' && this._unit === 'bit' &&
                   this._notation === 'scientific') ? 'ES2020' :
                    (this._notation === 'compact' &&
                     this._priority === 'morePrecision') ? 'ES2023' : null;
  }

  /* One line per probe shape per page, not per call. */
  var NF_PROBE_SEEN = {};

  function nf_probe_log(self, out) {
    if (NF_PROBE_SEEN[self._probe]) {
      return;
    }
    NF_PROBE_SEEN[self._probe] = true;
    try {
      console.log('NFPROBE ' + self._probe + ' => "' + out + '" (' +
                  (self._probe === 'ES2020' ? 'want "1E4 bits"' :
                     'want "100.00M"') + ')');
    } catch (e) { }
  }

  /* Currency carries two fraction digits and percent none, unless the
   * caller says otherwise; everything else keeps the old 0..3. */
  function nf_default_min(self) {
    return self._style === 'currency' ? 2 : 0;
  }
  function nf_default_max(self, min) {
    if (self._style === 'currency') { return Math.max(2, min); }
    if (self._style === 'percent') { return Math.max(0, min); }
    return Math.max(3, min);
  }

  NumberFormat.prototype.resolvedOptions = function () {
    var out = {
      locale: this._locale,
      numberingSystem: 'latn',
      style: this._style,
      notation: this._notation,
      unit: this._unit,
      unitDisplay: this._style === 'unit' ? this._unitDisplay : undefined,
      currency: this._currency,
      currencyDisplay: this._style === 'currency' ?
                         this._currencyDisplay : undefined,
      minimumIntegerDigits: 1,
      minimumFractionDigits: this._min === undefined ?
                               nf_default_min(this) : this._min,
      maximumFractionDigits: this._max === undefined ?
                               nf_default_max(this, nf_default_min(this)) :
                               this._max,
      useGrouping: this._group,
      signDisplay: this._sign,
      roundingPriority: this._priority,
      roundingMode: 'halfExpand'
    };

    if (this._notation === 'compact') {
      out.compactDisplay = this._compact;
    }
    /* Only present when the caller asked for them, as in a real one. */
    if (this._minsig !== undefined) {
      out.minimumSignificantDigits = this._minsig;
    }
    if (this._maxsig !== undefined) {
      out.maximumSignificantDigits = this._maxsig;
    }
    return out;
  };

  /* Long unit names differ from the identifier for the compound and
   * irregular ones only; everything else is the identifier, pluralised
   * with a plain -s. */
  var UNIT_LONG = {
    'kilometer-per-hour': 'kilometer per hour',
    'mile-per-hour': 'mile per hour',
    'liter-per-kilometer': 'liter per kilometer',
    'meter-per-second': 'meter per second',
    celsius: 'degree Celsius', fahrenheit: 'degree Fahrenheit',
    inch: 'inch', foot: 'foot', percent: 'percent'
  };
  var UNIT_PLURAL = {
    'degree Celsius': 'degrees Celsius',
    'degree Fahrenheit': 'degrees Fahrenheit',
    inch: 'inches', foot: 'feet', percent: 'percent',
    'kilometer per hour': 'kilometers per hour',
    'mile per hour': 'miles per hour',
    'liter per kilometer': 'liters per kilometer',
    'meter per second': 'meters per second'
  };

  function nf_frac_len(text) {
    var dot = text.indexOf('.');

    return dot < 0 ? 0 : text.length - dot - 1;
  }

  /* n.toFixed(d), but rounded the way Intl rounds: halfExpand on the
   * number's SHORTEST decimal form, not on the exact binary value.
   *
   * 6.85 is stored as 6.84999999999999964..., so toFixed(1) says "6.8";
   * ICU starts from "6.85" and says "6.9", and so does every browser's
   * Intl.NumberFormat (and 1.005 at two digits is "1.01", not "1.00").
   * String(n) is exactly that shortest form. */
  function nf_tofixed(n, d) {
    var abs = Math.abs(n);
    var m, digits, point, keep, up, i, c, ip, fp;

    if (!isFinite(n) || abs >= 1e21) {
      return n.toFixed(d);
    }
    m = /^(\d+)(?:\.(\d+))?(?:e([+-]\d+))?$/.exec(String(abs));
    if (!m) {
      return n.toFixed(d);
    }
    digits = m[1] + (m[2] || '');
    point = m[1].length + (m[3] ? parseInt(m[3], 10) : 0);
    keep = point + d;

    if (keep < 0) {
      digits = '';
    } else if (keep < digits.length) {
      up = digits.charCodeAt(keep) >= 53;          /* '5' */
      digits = digits.substring(0, keep);
      if (up) {
        for (i = digits.length - 1; i >= 0; i--) {
          c = digits.charCodeAt(i);
          if (c !== 57) {                          /* '9' */
            digits = digits.substring(0, i) + String.fromCharCode(c + 1) +
                     digits.substring(i + 1);
            break;
          }
          digits = digits.substring(0, i) + '0' + digits.substring(i + 1);
        }
        if (i < 0) {
          digits = '1' + digits;
          point++;
        }
      }
    }
    /* Line the digits up so there is at least one integer digit and
     * exactly d fraction digits. */
    if (point <= 0) {
      digits = new Array(1 - point + 1).join('0') + digits;
      point = 1;
    }
    while (digits.length < point + d) {
      digits += '0';
    }
    ip = digits.substring(0, point).replace(/^0+(?=\d)/, '');
    fp = digits.substring(point, point + d);
    return (n < 0 ? '-' : '') + ip + (d > 0 ? '.' + fp : '');
  }

  /* Round into [min,max] fraction digits. toFixed pads to max, so trim
   * back -- but only where there is a fraction to trim, or "100" loses
   * its zeros to the trailing-zero regexp. */
  function nf_fixed(n, min, max) {
    var text = nf_tofixed(n, Math.min(Math.max(max, 0), 100));

    if (max > min && text.indexOf('.') >= 0) {
      text = text.replace(/0+$/, '').replace(/\.$/, '');
      if (nf_frac_len(text) < min) {
        text = nf_tofixed(n, min);
      }
    }
    return text;
  }

  /* Significant digits of a decimal string: every digit once the leading
   * zeros are gone -- the trailing zeros of "100.00" are significant. */
  function nf_sig_len(text) {
    return text.replace(/[^0-9]/g, '').replace(/^0+/, '').length;
  }

  /* Drop trailing fraction zeros while more than `min` of them remain
   * significant. */
  function nf_trim_sig(text, min) {
    if (text.indexOf('.') < 0) {
      return text;
    }
    while (text.charAt(text.length - 1) === '0' &&
           nf_sig_len(text) > min) {
      text = text.substring(0, text.length - 1);
    }
    return text.replace(/\.$/, '');
  }

  /* 10^k, without libm.
   *
   * ColibriOS's pow() is not exact even at these tiny integer exponents:
   * pow(10,3) comes back a hair ABOVE 1000, so 10000/pow(10,3) is
   * 9.999999999999999 rather than 10 -- which is how `1E4` became `10E3`
   * and cost olx.ua the whole NumberFormat polyfill for a year. Repeated
   * multiplication is exact for every power a formatter meets (10^k is
   * representable up to k=22), and every divisor below comes from here.
   * The host's pow() gets this right, so no host harness would ever have
   * caught it -- the tell was NFPROBE in the guest's own log. */
  function nf_pow10(k) {
    var out = 1;
    var i;

    if (k < 0) {
      for (i = 0; i < -k; i++) { out /= 10; }
      return out;
    }
    for (i = 0; i < k; i++) { out *= 10; }
    return out;
  }

  /* Round to [min,max] significant digits (ToRawPrecision). */
  function nf_sig(n, min, max) {
    var abs = Math.abs(n);
    var exp, frac, step;

    if (n === 0) {
      return (0).toFixed(Math.max(0, Math.min(min, 100) - 1));
    }
    exp = Math.floor(Math.log(abs) / Math.LN10);
    /* log10 of an exact power of ten can land either side of the integer
     * in doubles; correct rather than trust it. */
    if (abs >= nf_pow10(exp + 1)) {
      exp++;
    } else if (abs < nf_pow10(exp)) {
      exp--;
    }

    frac = max - 1 - exp;
    if (frac >= 0) {
      return nf_trim_sig(n.toFixed(Math.min(frac, 100)), min);
    }
    step = nf_pow10(-frac);
    return String(Math.round(n / step) * step);
  }

  /* SetNumberFormatDigitOptions: significant digits win over fraction
   * digits, unless roundingPriority asks for both to be computed and the
   * more (or less) precise of the two kept. This is the corner
   * @formatjs probes -- 1e8 compact, sd 3, fd 2, morePrecision, which has
   * to come out "100.00" before the "M" is appended. */
  function nf_round(self, n) {
    var has_frac = self._min !== undefined || self._max !== undefined;
    var has_sig = self._minsig !== undefined || self._maxsig !== undefined;
    var fmin, fmax, byfrac, bysig;

    /* Compact with no digit options of its own: at most two significant
     * digits, which is what makes 1234 "1.2K" and 12345 "12K". */
    if (self._notation === 'compact' && !has_frac && !has_sig) {
      byfrac = nf_fixed(n, 0, 0);
      bysig = nf_sig(n, 1, 2);
      return nf_frac_len(bysig) > nf_frac_len(byfrac) ? bysig : byfrac;
    }

    fmin = self._min === undefined ? nf_default_min(self) : self._min;
    fmax = self._max === undefined ? nf_default_max(self, fmin) :
             Math.max(self._max, fmin);

    if (!has_sig) {
      return nf_fixed(n, fmin, fmax);
    }
    bysig = nf_sig(n, self._minsig === undefined ? 1 : self._minsig,
                   self._maxsig === undefined ? 21 : self._maxsig);
    if (!has_frac || self._priority === 'auto') {
      return bysig;
    }
    byfrac = nf_fixed(n, fmin, fmax);
    if (self._priority === 'lessPrecision') {
      return nf_frac_len(bysig) < nf_frac_len(byfrac) ? bysig : byfrac;
    }
    return nf_frac_len(bysig) > nf_frac_len(byfrac) ? bysig : byfrac;
  }

  /* Scientific/engineering notation. shouldPolyfill() for NumberFormat
   * asks for `1E4 bits` from 10000 with style:unit + notation:scientific,
   * and takes anything else as a broken implementation. */
  function nf_exponential(self, n) {
    var step = (self._notation === 'engineering') ? 3 : 1;
    var min = self._min === undefined ? 0 : self._min;
    var max = self._max === undefined ? Math.max(3, min) : self._max;
    var limit = nf_pow10(step);
    var exp = 0;
    var mant = n;
    var text, value, guard;

    if (n !== 0) {
      exp = Math.floor(Math.log(Math.abs(n)) / Math.LN10);
      if (step === 3) {
        exp = Math.floor(exp / 3) * 3;
      }
    }

    /* Normalise on the ROUNDED mantissa, not the raw one. Two things
     * push it out of [1,10): log() is off by a last bit at the exact
     * powers of ten, and rounding itself carries -- 9.9996 at three
     * digits is "10.000", which is 1E(exp+1) and not 10E(exp). Both are
     * the same fixup, so do it once, in a loop, on what will actually be
     * printed. Two passes always suffice; the guard is for a NaN. */
    for (guard = 0; guard < 4; guard++) {
      mant = n / nf_pow10(exp);
      if (self._maxsig !== undefined || self._minsig !== undefined) {
        text = nf_sig(mant, self._minsig === undefined ? 1 : self._minsig,
                      self._maxsig === undefined ? 21 : self._maxsig);
      } else {
        text = mant.toFixed(max);
        if (max > min && text.indexOf('.') >= 0) {
          text = text.replace(/0+$/, '').replace(/\.$/, '');
        }
      }
      if (n === 0) {
        break;
      }
      value = Math.abs(Number(text));
      if (value >= limit) {
        exp += step;
      } else if (value < 1) {
        exp -= step;
      } else {
        break;
      }
    }
    return text + 'E' + exp;
  }

  /* Divide down to a tier, round the mantissa, and name the tier. The
   * rounding has to happen here because it can carry: 999999 is 999.999
   * thousands, which rounds to 1000K -- ICU answers "1M", so a mantissa
   * that reaches a thousand moves up a tier. */
  function nf_compact(self, n) {
    var table = (NF_COMPACT[self._lang] || NF_COMPACT_EN)[
                  self._compact === 'long' ? 'long' : 'short'];
    var tier = 0;
    var text;

    while (tier < table.length - 1 &&
           n >= nf_pow10( 3 * (tier + 1))) {
      tier++;
    }
    text = nf_round(self, n / nf_pow10( 3 * tier));
    if (tier < table.length - 1 && Math.abs(Number(text)) >= 1000) {
      tier++;
      text = nf_round(self, n / nf_pow10( 3 * tier));
    }
    return { text: text, suffix: table[tier] };
  }

  /* Thousands separator and decimal point, both per locale. */
  function nf_group(self, text) {
    var dot = text.indexOf('.');
    var whole = dot < 0 ? text : text.substring(0, dot);
    var frac = dot < 0 ? '' : text.substring(dot + 1);

    if (self._group &&
        whole.length > (self._sep.min2 ? 4 : 3)) {
      whole = whole.replace(/\B(?=(\d{3})+(?!\d))/g, self._sep.group);
    }
    return whole + (frac ? self._sep.decimal + frac : '');
  }

  /* The currency sign, and which side of the number it goes. A locale
   * that groups with a space or a dot writes it after the amount
   * ("12 500 UAH-symbol"); en and its relatives write it in front. */
  function nf_currency_affix(self) {
    var code = String(self._currency).toUpperCase();
    var text = self._currencyDisplay === 'code' ? code :
                 (NF_CURRENCY_SYMBOL[code] || code);

    return {
      text: text,
      after: self._sep !== NF_SEP_DEFAULT || self._currencyDisplay === 'code'
    };
  }

  function nf_decorate(self, text, n) {
    var base, plural, affix;

    if (self._style === 'percent') {
      return text + '%';
    }
    if (self._style === 'currency' && self._currency) {
      affix = nf_currency_affix(self);
      return affix.after ? text + '\u00a0' + affix.text :
               affix.text + text;
    }
    if (self._style === 'unit' && self._unit) {
      if (self._unitDisplay !== 'long') {
        return text + ' ' + self._unit;
      }
      base = UNIT_LONG[self._unit] || self._unit.replace(/-/g, ' ');
      plural = (n === 1) ? base : (UNIT_PLURAL[base] || base + 's');
      return text + ' ' + plural;
    }
    return text;
  }

  /* The sign goes outside everything the style added, so a negative
   * dollar amount is "-$5.00" and not "$-5.00". */
  function nf_sign(self, n, neg, text) {
    if (neg) {
      return self._sign === 'never' ? text : '-' + text;
    }
    if (self._sign === 'always' ||
        (self._sign === 'exceptZero' && n !== 0)) {
      return '+' + text;
    }
    return text;
  }

  NumberFormat.prototype.format = function (value) {
    var n = Number(value);
    var neg, abs, tier, text;

    if (!isFinite(n)) {
      return String(n);
    }

    if (this._style === 'percent') {
      n = n * 100;
    }
    neg = n < 0;
    abs = Math.abs(n);

    if (this._notation === 'scientific' ||
        this._notation === 'engineering') {
      text = nf_sign(this, n, neg,
                     nf_decorate(this, nf_exponential(this, abs), abs));
      if (this._probe) {
        nf_probe_log(this, text);
      }
      return text;
    }

    if (this._notation === 'compact') {
      tier = nf_compact(this, abs);
      text = nf_group(this, tier.text) + tier.suffix;
    } else {
      text = nf_group(this, nf_round(this, abs));
    }
    text = nf_sign(this, n, neg, nf_decorate(this, text, abs));
    if (this._probe) {
      nf_probe_log(this, text);
    }
    return text;
  };

  /* @formatjs/intl reaches for formatToParts wherever it splices a number
   * into a message; without it those call sites throw. The separators it
   * has to recognise are this formatter's own, not en's. */
  NumberFormat.prototype.formatToParts = function (value) {
    var text = this.format(value);
    var sep = this._sep;
    var tail = this._style === 'currency' ? 'currency' :
                 this._style === 'unit' ? 'unit' :
                   this._notation === 'compact' ? 'compact' : 'literal';
    var parts = [];
    var seen_dot = false;
    var i = 0;
    var ch, run, type;

    while (i < text.length) {
      ch = text.charAt(i);
      if (ch >= '0' && ch <= '9') {
        run = '';
        while (i < text.length && text.charAt(i) >= '0' &&
               text.charAt(i) <= '9') {
          run += text.charAt(i);
          i++;
        }
        parts.push({ type: seen_dot ? 'fraction' : 'integer',
                     value: run });
        continue;
      }
      if (ch === sep.decimal) {
        seen_dot = true;
        type = 'decimal';
      } else if (ch === sep.group && !seen_dot &&
                 text.charAt(i + 1) >= '0' && text.charAt(i + 1) <= '9') {
        /* The same character separates the amount from a currency sign
         * in half these locales; there it is a literal, not a group. */
        type = 'group';
      } else if (ch === '-') {
        type = 'minusSign';
      } else if (ch === '+') {
        type = 'plusSign';
      } else if (ch === '%') {
        type = 'percentSign';
      } else if (ch === 'E') {
        type = 'exponentSeparator';
      } else {
        /* Whatever the style appended: one part, not one per letter.
         * The first character is taken unconditionally -- it may be the
         * group character serving as a currency spacer, and a run that
         * could come out empty would never advance i. */
        run = ch;
        i++;
        while (i < text.length && !/[0-9+\-%E]/.test(text.charAt(i)) &&
               text.charAt(i) !== sep.decimal) {
          run += text.charAt(i);
          i++;
        }
        parts.push({ type: /^[\s\u00a0]+$/.test(run) ? 'literal' : tail,
                     value: run });
        continue;
      }
      parts.push({ type: type, value: ch });
      i++;
    }
    return parts;
  };

  /* Likely-subtags for the languages this port actually meets; olx.ua
   * calls locale.maximize() unguarded and reads .region off the result,
   * so this cannot stay a stub. */
  var LOCALE_LIKELY = {
    en: ['Latn', 'US'], uk: ['Cyrl', 'UA'], ru: ['Cyrl', 'RU'],
    pl: ['Latn', 'PL'], de: ['Latn', 'DE'], fr: ['Latn', 'FR'],
    es: ['Latn', 'ES'], it: ['Latn', 'IT'], pt: ['Latn', 'PT'],
    ro: ['Latn', 'RO'], bg: ['Cyrl', 'BG'], kk: ['Cyrl', 'KZ'],
    uz: ['Latn', 'UZ'], tr: ['Latn', 'TR'], cs: ['Latn', 'CZ'],
    sk: ['Latn', 'SK'], hu: ['Latn', 'HU'], be: ['Cyrl', 'BY']
  };

  function Locale(tag) {
    var parts, i, p;

    if (!(this instanceof Locale)) {
      return new Locale(tag);
    }
    parts = String(tag && tag.baseName || tag || 'en-US')
              .replace(/_/g, '-').split('-');
    this.language = parts[0].toLowerCase();
    this.script = undefined;
    this.region = undefined;
    for (i = 1; i < parts.length; i++) {
      p = parts[i];
      if (p.length === 4 && this.script === undefined &&
          this.region === undefined) {
        this.script = p.charAt(0).toUpperCase() +
                        p.substring(1).toLowerCase();
      } else if ((p.length === 2 || p.length === 3) &&
                 this.region === undefined) {
        this.region = p.toUpperCase();
      } else {
        break;	/* variants/extensions: keep what we have */
      }
    }
    this.baseName = this.language +
      (this.script ? '-' + this.script : '') +
      (this.region ? '-' + this.region : '');
  }
  Locale.prototype.toString = function () {
    return this.baseName;
  };
  Locale.prototype.maximize = function () {
    var likely = LOCALE_LIKELY[this.language];
    var tag = this.language;

    tag += '-' + (this.script || (likely ? likely[0] : 'Latn'));
    tag += '-' + (this.region || (likely ? likely[1] :
                                    this.language.toUpperCase()));
    return new Locale(tag);
  };
  Locale.prototype.minimize = function () {
    return new Locale(this.language);
  };

  /* PluralRules: English cardinal/ordinal categories. Unlike the rest of
   * Intl this one is not optional to page code -- Gitea's plural helper
   * calls `new Intl.PluralRules(lang).select(n)` unguarded, so a missing
   * constructor is a TypeError inside a Vue computed, and every panel
   * that renders an "N jobs"-style count stays blank. */
  function PluralRules(locales, options) {
    if (!(this instanceof PluralRules)) {
      return new PluralRules(locales, options);
    }
    this._type = (options && options.type) === 'ordinal' ?
                   'ordinal' : 'cardinal';
    /* Visible fraction digits decide the category as much as the value
     * does: English "1" is one, but "1.00" is other. @formatjs's
     * shouldPolyfill() probes exactly that
     * (`new Intl.PluralRules("en", {minimumFractionDigits: 2}).select(1)`
     * must not be "one"), and ignoring the option cost olx.ua the whole
     * plural-rules polyfill. */
    this._minfrac = (options && options.minimumFractionDigits) || 0;
    this._minsig = (options && options.minimumSignificantDigits) || 0;
  }

  PluralRules.prototype.resolvedOptions = function () {
    return {
      locale: 'en-US',
      type: this._type,
      pluralCategories: this._type === 'ordinal' ?
                          ['one', 'two', 'few', 'other'] : ['one', 'other'],
      minimumFractionDigits: 0,
      maximumFractionDigits: 3
    };
  };

  PluralRules.prototype.select = function (value) {
    var n = Number(value);
    var tens, units;

    if (!isFinite(n)) {
      return 'other';
    }

    if (this._type === 'ordinal') {
      /* English ordinals: 1st/21st one, 2nd/22nd two, 3rd/23rd few,
       * but 11th/12th/13th are all other. */
      n = Math.abs(Math.floor(n));
      tens = n % 100;
      units = n % 10;
      if (tens >= 11 && tens <= 13) {
        return 'other';
      }
      if (units === 1) {
        return 'one';
      }
      if (units === 2) {
        return 'two';
      }
      if (units === 3) {
        return 'few';
      }
      return 'other';
    }

    /* Cardinal English: "one" needs an integer 1 AND no visible fraction
     * digits, so a formatter padding to two decimals makes it "other". */
    if (this._minfrac > 0 || this._minsig > 1) {
      return 'other';
    }
    return (n === 1) ? 'one' : 'other';
  };

  PluralRules.prototype.selectRange = function (start, end) {
    return this.select(end);
  };

  /* Collator: react-aria's useCollator constructs one during render
   * (olx.ua), so a missing constructor is an unhandled TypeError in the
   * middle of hydration and the page never finishes styling itself. */
  function Collator(locales, options) {
    if (!(this instanceof Collator)) {
      return new Collator(locales, options);
    }
    this._numeric = !!(options && options.numeric);
    this._sensitivity = (options && options.sensitivity) || 'variant';
    /* Bound so it can be passed bare, e.g. `array.sort(coll.compare)`. */
    this.compare = Collator_compare.bind(null, this);
  }

  function Collator_compare(self, a, b) {
    var na, nb;

    a = String(a);
    b = String(b);
    if (self._numeric) {
      na = parseFloat(a);
      nb = parseFloat(b);
      if (isFinite(na) && isFinite(nb) && na !== nb) {
        return na < nb ? -1 : 1;
      }
    }
    if (self._sensitivity === 'base' || self._sensitivity === 'accent') {
      a = a.toLowerCase();
      b = b.toLowerCase();
    }
    return a < b ? -1 : (a > b ? 1 : 0);
  }

  Collator.prototype.resolvedOptions = function () {
    return {
      locale: 'en-US',
      usage: 'sort',
      sensitivity: this._sensitivity,
      numeric: this._numeric,
      ignorePunctuation: false,
      collation: 'default',
      caseFirst: 'false'
    };
  };

  /* DisplayNames: `.of()` must return a string; the code itself is the
   * least-wrong answer for languages/regions we do not have tables for. */
  function DisplayNames(locales, options) {
    if (!(this instanceof DisplayNames)) {
      return new DisplayNames(locales, options);
    }
    this._type = (options && options.type) || 'language';
  }

  DisplayNames.prototype.of = function (code) {
    return String(code);
  };

  DisplayNames.prototype.resolvedOptions = function () {
    return {
      locale: 'en-US',
      style: 'long',
      type: this._type,
      fallback: 'code'
    };
  };

  /* ListFormat: English conjunction join. */
  function ListFormat(locales, options) {
    if (!(this instanceof ListFormat)) {
      return new ListFormat(locales, options);
    }
    this._word = (options && options.type) === 'disjunction' ?
                   'or' : 'and';
  }

  ListFormat.prototype.format = function (list) {
    var items = Array.prototype.slice.call(list || []).map(String);

    if (items.length <= 1) {
      return items.join('');
    }
    if (items.length === 2) {
      return items[0] + ' ' + this._word + ' ' + items[1];
    }
    return items.slice(0, -1).join(', ') + ', ' + this._word + ' ' +
             items[items.length - 1];
  };

  ListFormat.prototype.formatToParts = function (list) {
    var items = Array.prototype.slice.call(list || []).map(String);
    var parts = [];
    var i;

    for (i = 0; i < items.length; i++) {
      if (i > 0) {
        parts.push({
          type: 'literal',
          value: (i === items.length - 1) ?
                   ' ' + this._word + ' ' : ', '
        });
      }
      parts.push({ type: 'element', value: items[i] });
    }
    return parts;
  };

  ListFormat.prototype.resolvedOptions = function () {
    return { locale: 'en-US', type: 'conjunction', style: 'long' };
  };

  /* Intl.Segmenter.
   *
   * Not optional either: samsung.com's clientlib-base-ux25 builds one at
   * module scope (`new Intl.Segmenter(void 0, {granularity:"grapheme"})`),
   * so a missing constructor threw before `window.sg` was published and
   * every component script on the page then died on `sg.common.ready` --
   * the whole middle of the home page (hero copy, feature cards, both
   * carousels) stayed empty.
   *
   * segment() returns a real Array so both consumers work: spread /
   * `$jscomp.arrayFromIterable` (which passes an Array straight through)
   * and `.length` as a count. `containing()` is hung off it for the other
   * documented use. */
  function Segmenter(locales, options) {
    if (!(this instanceof Segmenter)) {
      return new Segmenter(locales, options);
    }
    this._granularity = (options && options.granularity) || 'grapheme';
  }

  /* Combining marks, ZWJ, variation selectors and the skin-tone modifiers:
   * the pieces that must never start a grapheme of their own. Full UAX #29
   * this is not, but it is right for text (accents, Devanagari matras) and
   * for the emoji sequences that make a naive per-code-point count wrong. */
  function isGraphemeExtend(cp) {
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x0483 && cp <= 0x0489) ||
           (cp >= 0x0591 && cp <= 0x05BD) ||
           (cp >= 0x0610 && cp <= 0x061A) ||
           (cp >= 0x064B && cp <= 0x065F) ||
           (cp >= 0x0900 && cp <= 0x0903) ||
           (cp >= 0x093A && cp <= 0x094F) ||
           (cp >= 0x0951 && cp <= 0x0957) ||
           (cp >= 0x0E31 && cp <= 0x0E3A) ||
           (cp >= 0x0E47 && cp <= 0x0E4E) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20F0) ||
           (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xFE20 && cp <= 0xFE2F) ||
           cp === 0x200D ||
           (cp >= 0x1F3FB && cp <= 0x1F3FF);
  }

  function isRegionalIndicator(cp) {
    return cp >= 0x1F1E6 && cp <= 0x1F1FF;
  }

  function codePointAt(str, i) {
    var c = str.charCodeAt(i), d;

    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < str.length) {
      d = str.charCodeAt(i + 1);
      if (d >= 0xDC00 && d <= 0xDFFF) {
        return { cp: (c - 0xD800) * 0x400 + d - 0xDC00 + 0x10000, len: 2 };
      }
    }
    return { cp: c, len: 1 };
  }

  function segmentGraphemes(str) {
    var out = [], i = 0, start, u, prevZWJ, ri;

    while (i < str.length) {
      start = i;
      u = codePointAt(str, i);
      i += u.len;

      /* CRLF is one grapheme. */
      if (u.cp === 13 && str.charCodeAt(i) === 10) {
        i++;
      }

      ri = isRegionalIndicator(u.cp);
      for (;;) {
        if (i >= str.length) {
          break;
        }
        u = codePointAt(str, i);
        if (isGraphemeExtend(u.cp)) {
          prevZWJ = (u.cp === 0x200D);
          i += u.len;
          /* A ZWJ glues whatever follows into the same cluster. */
          if (prevZWJ && i < str.length) {
            i += codePointAt(str, i).len;
          }
          continue;
        }
        /* A flag is exactly two regional indicators. */
        if (ri && isRegionalIndicator(u.cp)) {
          i += u.len;
          ri = false;
          continue;
        }
        break;
      }
      out.push(str.slice(start, i));
    }
    return out;
  }

  function isWordChar(ch) {
    return /[0-9A-Za-z\u00c0-\u024f\u0370-\u04ff\u0530-\u06ff]/.test(ch);
  }

  function segmentWords(str) {
    var out = [], i = 0, start, word;

    while (i < str.length) {
      start = i;
      word = isWordChar(str.charAt(i));
      do {
        i++;
      } while (i < str.length && isWordChar(str.charAt(i)) === word);
      out.push(str.slice(start, i));
    }
    return out;
  }

  function segmentSentences(str) {
    var out = str.match(/[^.!?\u3002\uff01\uff1f]*[.!?\u3002\uff01\uff1f]+\s*|[^.!?\u3002\uff01\uff1f]+/g);
    return out || (str.length ? [str] : []);
  }

  Segmenter.prototype.segment = function (input) {
    var str = String(input === undefined ? '' : input);
    var gran = this._granularity;
    var pieces = (gran === 'word') ? segmentWords(str) :
                   (gran === 'sentence') ? segmentSentences(str) :
                     segmentGraphemes(str);
    var segments = [];
    var index = 0;
    var i;

    for (i = 0; i < pieces.length; i++) {
      segments.push(gran === 'word' ? {
        segment: pieces[i],
        index: index,
        input: str,
        isWordLike: isWordChar(pieces[i].charAt(0))
      } : {
        segment: pieces[i],
        index: index,
        input: str
      });
      index += pieces[i].length;
    }

    segments.containing = function (n) {
      var j;

      n = (n === undefined) ? 0 : Number(n);
      for (j = 0; j < this.length; j++) {
        if (n >= this[j].index &&
            n < this[j].index + this[j].segment.length) {
          return this[j];
        }
      }
      return undefined;
    };

    return segments;
  };

  Segmenter.prototype.resolvedOptions = function () {
    return { locale: 'en-US', granularity: this._granularity };
  };

  /* Everything claims to support whatever it is asked about; the
   * formatting above is locale-blind anyway, and react-aria probes
   * `Intl.DateTimeFormat.supportedLocalesOf([lang])` just to decide
   * whether the language tag is usable at all. */
  var SLO_SEEN = {};

  function supportedLocalesOf(locales) {
    var out = (locales === undefined) ? [] :
                (typeof locales === 'string') ? [locales] :
                  Array.prototype.slice.call(locales).map(String);
    var who;

    /* The other half of a formatjs shouldPolyfill() -- it asks whether
     * `es` is supported to tell a real ICU from an English-only one.
     * Logged once per constructor, for the same reason as NFPROBE. */
    try {
      who = (this && (this['\x01\x01NSK_defName'] || this.name)) || '?';
      if (!SLO_SEEN[who]) {
        SLO_SEEN[who] = true;
        console.log('NFPROBE ' + who + '.supportedLocalesOf(' +
                    JSON.stringify(locales) + ') => ' +
                    JSON.stringify(out));
      }
    } catch (e) { }
    return out;
  }

  DateTimeFormat.supportedLocalesOf = supportedLocalesOf;
  RelativeTimeFormat.supportedLocalesOf = supportedLocalesOf;
  NumberFormat.supportedLocalesOf = supportedLocalesOf;
  PluralRules.supportedLocalesOf = supportedLocalesOf;
  Collator.supportedLocalesOf = supportedLocalesOf;
  DisplayNames.supportedLocalesOf = supportedLocalesOf;
  ListFormat.supportedLocalesOf = supportedLocalesOf;
  Segmenter.supportedLocalesOf = supportedLocalesOf;

  def('Intl', {
    DateTimeFormat: DateTimeFormat,
    RelativeTimeFormat: RelativeTimeFormat,
    NumberFormat: NumberFormat,
    PluralRules: PluralRules,
    Locale: Locale,
    Collator: Collator,
    DisplayNames: DisplayNames,
    ListFormat: ListFormat,
    Segmenter: Segmenter,
    getCanonicalLocales: function (locales) {
      if (locales === undefined) {
        return [];
      }
      return (typeof locales === 'string') ? [locales] :
               Array.prototype.slice.call(locales);
    },
    /* ECMA-402 Intl.supportedValuesOf(key). Pages call it at module
     * top level, not behind a feature test, so a missing method is a
     * dead bundle. daily.bandcamp.com's web_components bundle -- the
     * one that defines <menu-bar>, the logo and Sign up / Log in of
     * every page -- evaluated
     *
     *     id = Intl.supportedValuesOf("timeZone")
     *
     * for a release-scheduling widget nobody was going to open, threw
     * TypeError at the top of the script, and the whole header stayed
     * an empty 53px strip.
     *
     * The lists are short on purpose. The time zones are the ones
     * pages actually offer in a picker; DateTimeFormat above treats
     * every zone but UTC as the local one anyway, so a long table
     * would only pretend. Sorted, as the spec requires. */
    supportedValuesOf: function (key) {
      var tables = {
        calendar: ['gregory', 'iso8601'],
        collation: ['default'],
        currency: ['AUD', 'BRL', 'CAD', 'CHF', 'CNY', 'CZK', 'DKK',
                   'EUR', 'GBP', 'HKD', 'HUF', 'ILS', 'INR', 'JPY',
                   'KRW', 'MXN', 'NOK', 'NZD', 'PLN', 'RUB', 'SEK',
                   'SGD', 'TRY', 'UAH', 'USD', 'ZAR'],
        numberingSystem: ['latn'],
        timeZone: ['Africa/Cairo', 'Africa/Johannesburg',
                   'Africa/Lagos', 'America/Anchorage',
                   'America/Argentina/Buenos_Aires', 'America/Bogota',
                   'America/Chicago', 'America/Denver',
                   'America/Halifax', 'America/Los_Angeles',
                   'America/Mexico_City', 'America/New_York',
                   'America/Phoenix', 'America/Sao_Paulo',
                   'America/Toronto', 'America/Vancouver',
                   'Asia/Bangkok', 'Asia/Dubai', 'Asia/Hong_Kong',
                   'Asia/Jakarta', 'Asia/Jerusalem', 'Asia/Kolkata',
                   'Asia/Seoul', 'Asia/Shanghai', 'Asia/Singapore',
                   'Asia/Tokyo', 'Asia/Yekaterinburg',
                   'Atlantic/Reykjavik', 'Australia/Perth',
                   'Australia/Sydney', 'Europe/Amsterdam',
                   'Europe/Athens', 'Europe/Berlin', 'Europe/Helsinki',
                   'Europe/Istanbul', 'Europe/Kyiv', 'Europe/Lisbon',
                   'Europe/London', 'Europe/Madrid', 'Europe/Minsk',
                   'Europe/Moscow', 'Europe/Paris', 'Europe/Prague',
                   'Europe/Rome', 'Europe/Stockholm', 'Europe/Warsaw',
                   'Pacific/Auckland', 'Pacific/Honolulu', 'UTC'],
        unit: ['byte', 'celsius', 'centimeter', 'day', 'degree',
               'fahrenheit', 'foot', 'gigabyte', 'gram', 'hour',
               'inch', 'kilobyte', 'kilogram', 'kilometer', 'liter',
               'megabyte', 'meter', 'mile', 'millimeter', 'millisecond',
               'minute', 'month', 'percent', 'pound', 'second', 'week',
               'year']
      };
      var list = tables[String(key)];
      if (list === undefined) {
        throw new RangeError('Invalid key : ' + key);
      }
      return list.slice();
    }
  });
})
