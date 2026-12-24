// The game for this browser: with WebAssembly's vectors where it has them, without where not (tools/web/build_wasm.sh builds both). The page
// asks for ghvita.js?v=N: the one picked is asked for with the same N, so it's as new as the page
(function () {
    var me = document.currentScript, at = me ? me.src : 'ghvita.js', simd = false;
    try {
        // (a function of one vector instruction: a browser without them won't have it)
        simd = WebAssembly.validate(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0, 1, 5, 1, 96, 0, 1, 123, 3, 2, 1, 0, 10, 10, 1, 8, 0, 65, 0, 253, 15, 253, 98, 11]));
    } catch (e) {}
    if (/[?&]nosimd\b/.test(location.search))
        simd = false;                   // tests
    var s = document.createElement('script');
    s.async = true;
    s.src = at.replace(/ghvita\.js/, simd ? 'ghvita_simd.js' : 'ghvita_plain.js');
    s.onerror = me && me.onerror;
    document.body.appendChild(s);
})();
