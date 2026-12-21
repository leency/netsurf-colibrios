/* ---- YouTube video, fetched and played by us ------------------------ *
 *
 * YouTube's web player cannot play here and never will: the WEB client's
 * player response carries no stream URLs at all, only a SABR endpoint that
 * is spoken through Media Source Extensions. With no MediaSource the player
 * calls play() on a <video> that was never given a source, gets the error
 * event, and puts up its own "An error occurred" card.
 *
 * The media is ordinary, though. The same /youtubei/v1/player endpoint
 * asked as the IOS client answers with plain, unsigned googlevideo URLs
 * (no signatureCipher, no n-parameter to run base.js for): H.264 video
 * and AAC audio as two separate fragmented-MP4 files, which the mov
 * demuxer already reads -- it is the shape BBC's DASH assembles to.
 *
 * Two things decide how they are fetched:
 * - a plain GET of the whole file is throttled to about playback rate
 *   (40 KB/s measured), while `&range=a-b` pieces of a few megabytes come
 *   at full speed (1.1 MB/s). So the file is read in ranges and joined.
 * - the decoder takes one stream, so the audio goes to a box-less
 *   Audio element that follows the <video>'s play and pause events.
 *
 * 240p is taken when it fits (a four-minute clip is ~4 MB of video and
 * ~3.5 MB of audio), smaller when the video is long. Nothing is fetched
 * until the user clicks the player.
 */
(function (global, nsk) {
  "use strict";

  if (!/(^|\.)youtube\.com$/i.test(String(location.hostname))) {
    return;
  }
  if (typeof global.nsBufferToDataURL !== 'function') {
    return;
  }
  /* With Media Source Extensions (the section further down) YouTube's own
   * player plays, and this overlay would sit on top of it. */
  if (typeof global.nsMse === 'function' &&
      global.nsMse('type', 'video/mp4; codecs="avc1.4d401e"',
                   0, 0, 0, 0, 0, 0, 0) === true) {
    return;
  }

  var CHUNK = 4 * 1048576;
  var MAXBYTES = 64 * 1048576;
  var IOS_VERSION = '20.10.4';
  /* Bumped on every navigation; a download that sees a different value
   * belongs to a page that is gone and stops. */
  var session = 0;
  var current = null;
  var lastHref = '';

  function log(s) {
    try { console.log('NSYT ' + s); } catch (e) { /* - */ }
  }

  function videoId() {
    var m;

    if (location.pathname !== '/watch') {
      return null;
    }
    m = /[?&]v=([\w-]{11})/.exec(location.search);
    return m ? m[1] : null;
  }

  function playerBox() {
    return document.querySelector('ytd-watch-flexy #movie_player') ||
           document.getElementById('movie_player');
  }

  function cfg(name) {
    try {
      if (global.ytcfg && typeof global.ytcfg.get === 'function') {
        return global.ytcfg.get(name);
      }
    } catch (e) { /* - */ }
    return undefined;
  }

  function connected(node) {
    var n = node;

    while (n) {
      if (n === document) { return true; }
      n = n.parentNode;
    }
    return false;
  }

  function playerResponse(id) {
    var client = {
      clientName: 'IOS',
      clientVersion: IOS_VERSION,
      deviceMake: 'Apple',
      deviceModel: 'iPhone16,2',
      osName: 'iPhone',
      osVersion: '18.3.2.22D82',
      hl: cfg('HL') || 'en',
      gl: cfg('GL') || 'US'
    };

    return fetch('/youtubei/v1/player?prettyPrint=false', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'X-YouTube-Client-Name': '5',
        'X-YouTube-Client-Version': IOS_VERSION
      },
      body: JSON.stringify({
        context: { client: client },
        videoId: id,
        contentCheckOk: true,
        racyCheckOk: true
      })
    }).then(function (r) {
      if (!r.ok) { throw new Error('player HTTP ' + r.status); }
      return r.json();
    });
  }

  /* The lowest AAC-LC audio, and the tallest H.264 video up to 240p whose
   * size together with it stays under MAXBYTES; failing that, the smallest
   * video there is. VP9 and AV1 are not in this decoder's build. */
  function pickFormats(sd) {
    var fs = (sd && sd.adaptiveFormats) || [];
    var vids = [];
    var audio = null;
    var video = null;
    var i, f, mt, len;

    for (i = 0; i < fs.length; i++) {
      f = fs[i];
      mt = String(f.mimeType || '');
      len = +f.contentLength || 0;
      if (!f.url || len <= 0) {
        continue;
      }
      if (/^video\/mp4/.test(mt) && mt.indexOf('avc1') >= 0) {
        vids.push(f);
      } else if (/^audio\/mp4/.test(mt) && mt.indexOf('mp4a.40.2') >= 0) {
        if (audio === null || len < +audio.contentLength) {
          audio = f;
        }
      }
    }
    if (vids.length === 0) {
      return null;
    }
    vids.sort(function (a, b) {
      return (+a.height || 0) - (+b.height || 0);
    });
    len = audio ? +audio.contentLength : 0;
    for (i = 0; i < vids.length; i++) {
      if ((+vids[i].height || 0) <= 240 &&
          len + (+vids[i].contentLength) <= MAXBYTES) {
        video = vids[i];
      }
    }
    return { video: video || vids[0], audio: audio };
  }

  /* A fresh URL for the same format. Some player responses hand out URLs
   * that googlevideo refuses outright -- 403 on every range, whatever the
   * headers -- while the next response for the same video downloads fine
   * (seen 13.09 on v4EkcZgEcVo, itag 160). Retrying the same URL cannot
   * help; asking again can, and the download resumes where it stopped. */
  function renewUrl(id, itag) {
    return playerResponse(id).then(function (pr) {
      var fs = (pr && pr.streamingData &&
                pr.streamingData.adaptiveFormats) || [];
      var i;

      for (i = 0; i < fs.length; i++) {
        if (fs[i].itag === itag && fs[i].url) {
          return fs[i].url;
        }
      }
      throw new Error('itag ' + itag + ' gone from the new response');
    });
  }

  function fetchRanged(url, len, sid, onBytes, renew) {
    return new Promise(function (resolve, reject) {
      var all = new Uint8Array(len);
      var at = 0;
      var tries = 0;
      var renewals = 0;

      function next() {
        var end;

        if (sid !== session) {
          reject(new Error('cancelled'));
          return;
        }
        if (at >= len) {
          resolve(all);
          return;
        }
        end = Math.min(len, at + CHUNK) - 1;
        fetch(url + '&range=' + at + '-' + end)
          .then(function (r) {
            if (!r.ok) { throw new Error('HTTP ' + r.status); }
            return r.arrayBuffer();
          })
          .then(function (buf) {
            var b = new Uint8Array(buf);

            if (b.length === 0) { throw new Error('empty range'); }
            if (at + b.length > len) { b = b.subarray(0, len - at); }
            all.set(b, at);
            at += b.length;
            tries = 0;
            onBytes(b.length);
            next();
          })
          .catch(function (e) {
            var wait;

            if (sid !== session) {
              reject(e);
              return;
            }
            /* A refusal came in bursts of minutes, so the new URL is
             * asked for after a pause that grows. */
            if (/HTTP 403/.test(String(e)) && renew && renewals < 3) {
              wait = 3000 << renewals;
              renewals++;
              log('range at ' + at + ' refused (403), new URL in ' +
                  wait + ' ms (' + renewals + '/3)');
              setTimeout(function () {
                if (sid !== session) {
                  reject(new Error('cancelled'));
                  return;
                }
                renew().then(function (u) {
                  url = u;
                  tries = 0;
                  next();
                }, reject);
              }, wait);
              return;
            }
            if (++tries < 3) {
              log('range at ' + at + ' failed: ' + e + ', retrying');
              next();
              return;
            }
            reject(e);
          });
      }
      next();
    });
  }

  function mb(n) {
    return (n / 1048576).toFixed(1);
  }

  function setStatus(text) {
    if (current) {
      current.overlay.textContent = text;
    }
  }

  function start() {
    var cur = current;
    var sid = session;
    var total = 0;
    var got = 0;
    var plan;

    if (!cur || cur.started) { return; }
    cur.started = true;
    setStatus('Resolving video...');
    log('video ' + cur.id);

    function progress(n) {
      got += n;
      if (sid === session) {
        setStatus('Loading ' + plan.video.height + 'p: ' + mb(got) +
                  ' / ' + mb(total) + ' MB');
      }
    }

    playerResponse(cur.id)
      .then(function (pr) {
        var ps = (pr && pr.playabilityStatus) || {};

        if (ps.status !== 'OK') {
          throw new Error(ps.reason || ps.status || 'no player response');
        }
        plan = pickFormats(pr.streamingData);
        if (plan === null) {
          throw new Error('no H.264 stream offered');
        }
        total = +plan.video.contentLength +
                (plan.audio ? +plan.audio.contentLength : 0);
        log('itag ' + plan.video.itag + ' ' + plan.video.height + 'p ' +
            plan.video.contentLength + ' bytes, audio ' +
            (plan.audio ? plan.audio.itag + ' ' +
             plan.audio.contentLength + ' bytes' : 'none'));
        return fetchRanged(plan.video.url, +plan.video.contentLength,
                           sid, progress, function () {
                             return renewUrl(cur.id, plan.video.itag);
                           });
      })
      .then(function (vbytes) {
        cur.videoUrl = global.nsBufferToDataURL(vbytes.buffer,
                                                'video/mp4');
        if (!plan.audio) { return null; }
        return fetchRanged(plan.audio.url, +plan.audio.contentLength,
                           sid, progress, function () {
                             return renewUrl(cur.id, plan.audio.itag);
                           });
      })
      .then(function (abytes) {
        if (sid !== session) { return; }
        attach(cur, abytes ?
               global.nsBufferToDataURL(abytes.buffer, 'audio/mp4') :
               null);
      })
      .catch(function (e) {
        log('failed: ' + e);
        if (sid === session) {
          setStatus('Video failed: ' + e);
          cur.started = false;
        }
      });
  }

  function attach(cur, audioUrl) {
    var v = document.createElement('video');
    var a = null;

    log('attached, ' + cur.videoUrl.length + ' chars of video' +
        (audioUrl ? ', ' + audioUrl.length + ' of audio' : ''));
    v.setAttribute('src', cur.videoUrl);
    v.setAttribute('autoplay', 'autoplay');
    v.style.cssText = 'display:block;width:100%;height:100%;' +
                      'background:#000';
    cur.videoUrl = null;

    if (audioUrl && typeof global.Audio === 'function') {
      a = new global.Audio(audioUrl);
      v.addEventListener('play', function () { a.play(); }, false);
      v.addEventListener('playing', function () { a.play(); }, false);
      v.addEventListener('pause', function () { a.pause(); }, false);
      v.addEventListener('ended', function () { a.pause(); }, false);
    }
    cur.video = v;
    cur.audio = a;
    cur.overlay.textContent = '';
    cur.overlay.style.cursor = 'default';
    cur.overlay.appendChild(v);
  }

  function teardown() {
    var cur = current;

    session++;
    current = null;
    if (!cur) { return; }
    try { if (cur.audio) { cur.audio.pause(); } } catch (e) { /* - */ }
    try { if (cur.video) { cur.video.pause(); } } catch (e2) { /* - */ }
    try {
      if (cur.overlay.parentNode) {
        cur.overlay.parentNode.removeChild(cur.overlay);
      }
    } catch (e3) { /* - */ }
  }

  function makeOverlay(cur) {
    var o = document.createElement('div');

    o.style.cssText = 'position:absolute;left:0;top:0;right:0;bottom:0;' +
        'z-index:2147483000;background:#000;color:#fff;' +
        'font:16px sans-serif;display:flex;align-items:center;' +
        'justify-content:center;text-align:center;cursor:pointer';
    o.textContent = 'Click to play';
    o.addEventListener('click', function (e) {
      e.stopPropagation();
      start();
    }, false);
    cur.overlay = o;
    return o;
  }

  /* Called on every navigation and from a slow poll: YouTube is a
   * single-page app, and its player element comes and goes (and is
   * sometimes rebuilt under an overlay already placed). */
  function refresh() {
    var id = videoId();
    var box;

    lastHref = String(location.href);
    if (current && current.id !== id) {
      teardown();
    }
    if (id === null) {
      return;
    }
    box = playerBox();
    if (!box) {
      return;
    }
    if (!current) {
      current = { id: id, started: false };
      makeOverlay(current);
      log('armed on ' + id);
    }
    if (current.overlay.parentNode !== box || !connected(box)) {
      box.appendChild(current.overlay);
    }
  }

  try {
    document.addEventListener('yt-navigate-finish', refresh, false);
    setInterval(function () {
      if (String(location.href) !== lastHref ||
          (videoId() !== null &&
           (!current || !connected(current.overlay)))) {
        refresh();
      }
    }, 1500);
  } catch (e) { /* - */ }
})
