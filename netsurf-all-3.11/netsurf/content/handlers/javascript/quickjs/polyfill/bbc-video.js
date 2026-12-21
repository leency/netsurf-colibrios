/* ---- BBC video, fetched and played by us ---------------------------- *
 *
 * BBC's own player (SMP, inside <smp-toucan-player>) will not play here and
 * says so itself: "This player no longer works properly on your device",
 * error 1041. It decides that from window.MediaSource and the User-Agent,
 * and both answers are honest -- there is no Media Source Extensions
 * implementation in this browser, and we are not Safari.
 *
 * But the media itself is ordinary. mediaselector offers the clip as DASH
 * as well as HLS, and the DASH form is fragmented MP4: an init segment plus
 * a few dozen .m4s fragments which, concatenated in order, are a plain
 * MP4 byte stream that the mov demuxer this port already links reads
 * without complaint (verified: init + 3 fragments -> h264 384x216,
 * 11.52 s). So instead of teaching SMP to work, take the same URL SMP
 * would have used, assemble the stream, and hand it to a <video>.
 *
 * The smallest representation is the one taken: 384x216 at 281 kbit/s is
 * about 4 MB for a two-minute clip and is the right size for the machines
 * this port runs on. Video only for now -- DASH keeps audio in a separate
 * representation, and the decoder here takes one stream.
 *
 * Nothing is fetched until the user presses play.
 */
(function (global, nsk) {
  "use strict";

  if (!/(^|\.)bbc\.(com|co\.uk)$/i.test(String(location.hostname))) {
    return;
  }
  if (typeof global.nsBufferToDataURL !== 'function') {
    return;
  }

  /* mediaset=pc rather than iptv-all: iptv-all's smallest video
   * representation is 827 kbit/s (704x396), where pc goes down to
   * 281 kbit/s (384x216) -- 4 MB instead of 12 for a two-minute
   * clip, and the right size for the screen anyway. */
  var MSBASE = 'https://open.live.bbc.co.uk/mediaselector/6/select/' +
               'version/2.0/mediaset/pc/vpid/';
  var jsonpSeq = 0;
  var busy = false;

  function log(s) {
    try { console.log('NSDASH ' + s); } catch (e) { /* - */ }
  }

  /* The version id (BBC's "vpid") is in the page's own serialised data,
   * not in any attribute of the player element. */
  function findVpid() {
    var scripts = document.getElementsByTagName('script');
    var i, text, m;

    for (i = 0; i < scripts.length; i++) {
      text = scripts[i].text || scripts[i].textContent || '';
      if (text.indexOf('versionId') < 0) {
        continue;
      }
      m = /"versionId"\s*:\s*"([A-Za-z0-9]+)"/.exec(text);
      if (m) {
        return m[1];
      }
    }
    return null;
  }

  /* mediaselector sends no CORS headers, which is why BBC's own code asks
   * it for JSONP. Do the same rather than fight it. */
  function mediaselector(vpid, cb) {
    var name = 'nsDashCb' + (++jsonpSeq);
    var el = document.createElement('script');
    var settled = false;

    function cleanup() {
      try {
        if (el.parentNode) { el.parentNode.removeChild(el); }
      } catch (e) { /* - */ }
      try { global[name] = undefined; } catch (e2) { /* - */ }
    }

    global[name] = function (data) {
      if (settled) { return; }
      settled = true;
      cleanup();
      cb(data);
    };
    el.onerror = function () {
      if (settled) { return; }
      settled = true;
      cleanup();
      cb(null);
    };
    el.src = MSBASE + encodeURIComponent(vpid) +
             '/format/jsfunc/' + name + '/';
    (document.head || document.documentElement).appendChild(el);
  }

  function pickDash(ms) {
    var best = null;
    var media = (ms && ms.media) || [];
    var i, j, conns, c;

    for (i = 0; i < media.length; i++) {
      if (media[i].type !== 'video/mp4') {
        continue;
      }
      conns = media[i].connection || [];
      for (j = 0; j < conns.length; j++) {
        c = conns[j];
        if (c.transferFormat !== 'dash' || c.protocol !== 'https') {
          continue;
        }
        if (best === null ||
            (+c.priority || 99) < (+best.priority || 99)) {
          best = c;
        }
      }
    }
    return best;
  }

  function isoDuration(text) {
    var m = /PT(?:(\d+)H)?(?:(\d+)M)?([\d.]+)S/.exec(String(text));

    if (!m) { return 0; }
    return (+(m[1] || 0)) * 3600 + (+(m[2] || 0)) * 60 + (+(m[3] || 0));
  }

  function resolve(base, rel) {
    try {
      return new URL(rel, base).href;
    } catch (e) {
      return base.replace(/[^/]*$/, '') + rel;
    }
  }

  /* Enough of an MPD reader for a static (VOD) manifest with a
   * SegmentTemplate: the shape Unified Streaming produces and BBC serves.
   * Regex rather than DOMParser because the interesting part is four
   * attributes and one number. */
  function parseMpd(text, mpdUrl) {
    var query = mpdUrl.indexOf('?') >= 0 ?
                mpdUrl.slice(mpdUrl.indexOf('?')) : '';
    var noQuery = mpdUrl.split('?')[0];
    var baseTag = /<BaseURL>([^<]*)<\/BaseURL>/.exec(text);
    var root = resolve(noQuery, baseTag ? baseTag[1] : '');
    var total = isoDuration(
          (/mediaPresentationDuration="([^"]+)"/.exec(text) || [])[1]);
    var best = null;
    var re = /<Representation\s+id="(video=\d+)"\s+bandwidth="(\d+)"([\s\S]*?)<\/Representation>/g;
    var m, tmpl, init, media, timescale, segdur, urls, n, count;

    while ((m = re.exec(text)) !== null) {
      if (best === null || (+m[2]) < best.bandwidth) {
        best = { id: m[1], bandwidth: +m[2], body: m[3] };
      }
    }
    if (best === null || total <= 0) {
      return null;
    }

    tmpl = best.body;
    init = (/initialization="([^"]+)"/.exec(tmpl) || [])[1];
    media = (/media="([^"]+)"/.exec(tmpl) || [])[1];
    timescale = +((/timescale="(\d+)"/.exec(tmpl) || [])[1] || 0);
    segdur = +((/duration="(\d+)"/.exec(tmpl) || [])[1] || 0);

    if (!init || !media || !timescale || !segdur) {
      return null;
    }

    count = Math.ceil(total / (segdur / timescale));
    urls = [resolve(root, init.replace(/\$RepresentationID\$/g, best.id)) +
            query];
    for (n = 1; n <= count; n++) {
      urls.push(resolve(root,
            media.replace(/\$RepresentationID\$/g, best.id)
                 .replace(/\$Number\$/g, String(n))) + query);
    }

    return {
      id: best.id,
      bandwidth: best.bandwidth,
      duration: total,
      urls: urls
    };
  }

  function fetchAll(urls, onProgress, done) {
    var parts = [];
    var total = 0;
    var i = 0;

    function next() {
      if (i >= urls.length) {
        done(parts, total);
        return;
      }
      fetch(urls[i], { cache: 'force-cache' })
        .then(function (r) {
          if (!r.ok) { throw new Error('HTTP ' + r.status); }
          return r.arrayBuffer();
        })
        .then(function (buf) {
          parts.push(new Uint8Array(buf));
          total += buf.byteLength;
          i++;
          onProgress(i, urls.length, total);
          next();
        })
        .catch(function (e) {
          /* A manifest's segment count is computed from the declared
           * duration, so the last one can be one past the end. Anything
           * else that fails just truncates the clip rather than losing
           * it. */
          log('segment ' + i + ' failed: ' + e + ' (stopping with ' +
              parts.length + ')');
          done(parts, total);
        });
    }
    next();
  }

  function joinParts(parts, total) {
    var all = new Uint8Array(total);
    var at = 0;
    var i;

    for (i = 0; i < parts.length; i++) {
      all.set(parts[i], at);
      at += parts[i].length;
    }
    return all;
  }

  function showStatus(container, text) {
    var box = container.__nsDashStatus;

    if (!box) {
      box = document.createElement('div');
      box.style.cssText = 'position:absolute;left:0;right:0;top:45%;' +
          'text-align:center;color:#fff;font:14px sans-serif;z-index:1000';
      container.style.position = container.style.position || 'relative';
      container.appendChild(box);
      container.__nsDashStatus = box;
    }
    box.textContent = text;
  }

  function play(container, vpid) {
    if (busy) { return; }
    busy = true;
    log('vpid=' + vpid);
    showStatus(container, 'Resolving video...');

    mediaselector(vpid, function (ms) {
      var conn = pickDash(ms);

      if (!conn) {
        log('no dash connection in the mediaselector answer');
        showStatus(container, 'No playable stream');
        busy = false;
        return;
      }
      log('dash ' + String(conn.href).slice(0, 80));
      showStatus(container, 'Reading manifest...');

      fetch(conn.href)
        .then(function (r) { return r.text(); })
        .then(function (text) {
          var plan = parseMpd(text, conn.href);

          if (plan === null) {
            throw new Error('manifest not understood');
          }
          log('representation ' + plan.id + ' ' + plan.bandwidth +
              ' bps, ' + (plan.urls.length - 1) + ' segments, ' +
              Math.round(plan.duration) + 's');

          fetchAll(plan.urls, function (n, of, bytes) {
            showStatus(container, 'Loading video ' + n + '/' + of +
                       ' (' + Math.round(bytes / 1024) + ' KB)');
          }, function (parts, total) {
            var url;

            if (parts.length < 2) {
              showStatus(container, 'Video failed to load');
              busy = false;
              return;
            }
            log('assembled ' + total + ' bytes from ' + parts.length +
                ' parts');
            showStatus(container, 'Decoding...');
            url = global.nsBufferToDataURL(joinParts(parts, total).buffer,
                                           'video/mp4');
            attach(container, url);
            busy = false;
          });
        })
        .catch(function (e) {
          log('failed: ' + e);
          showStatus(container, 'Video failed: ' + e);
          busy = false;
        });
    });
  }

  function attach(container, url) {
    var v = document.createElement('video');

    v.setAttribute('src', url);
    v.setAttribute('controls', 'controls');
    v.setAttribute('autoplay', 'autoplay');
    v.style.width = '100%';
    v.style.height = 'auto';
    v.style.display = 'block';

    try {
      container.innerHTML = '';
    } catch (e) { /* - */ }
    container.__nsDashStatus = null;
    container.appendChild(v);
    log('<video> attached, ' + url.length + ' chars of data: URL');
  }

  function containerOf(node) {
    var n = node;
    var depth = 0;

    while (n && depth++ < 12) {
      if (n.id && String(n.id).indexOf('spa-player') === 0) {
        return n;
      }
      if (n.tagName && n.tagName.toLowerCase() === 'smp-toucan-player') {
        return n.parentNode || n;
      }
      n = n.parentNode;
    }
    return null;
  }

  /* Click-driven: a four-megabyte download is not something to start on
   * every article that happens to carry a clip. */
  function onClick(e) {
    var container = containerOf(e.target);
    var vpid;

    if (container === null) {
      return;
    }
    vpid = findVpid();
    if (vpid === null) {
      log('a player was clicked but no versionId is in the page');
      return;
    }
    play(container, vpid);
  }

  function arm() {
    try {
      document.addEventListener('click', onClick, true);
      log('armed on ' + location.hostname);
    } catch (e) { /* - */ }
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', arm, false);
  } else {
    arm();
  }
})
