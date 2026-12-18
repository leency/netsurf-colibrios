var INIT = { url: 'https://www.google.com/recaptcha/api2/webworker.js?hl=en&v=8x-4t2pegToiW8KmThtO4AQt',
             name: '', origin: 'https://www.google.com', secure: true,
             nav: { userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36', languages: ['en-US', 'en'], hardwareConcurrency: 1, deviceMemory: 1 },
             inlined: ['https://www.gstatic.com/recaptcha/releases/8x-4t2pegToiW8KmThtO4AQt/recaptcha__en.js'] };
var t0 = now(), n = 0;
function recv(env, tag) {
  n++;
  print(Math.round(now() - t0) + 'ms', env.t, JSON.stringify(env).slice(0, 300));
  if (n > 20) done();
}
