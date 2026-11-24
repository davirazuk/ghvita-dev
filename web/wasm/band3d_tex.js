
  var Module = typeof Module !== 'undefined' ? Module : {};

  if (!Module['expectedDataFileDownloads']) Module['expectedDataFileDownloads'] = 0;
  Module['expectedDataFileDownloads']++;
  (() => {
    // Do not attempt to redownload the virtual filesystem data when in a pthread or a Wasm Worker context.
    var isPthread = typeof ENVIRONMENT_IS_PTHREAD !== 'undefined' && ENVIRONMENT_IS_PTHREAD;
    var isWasmWorker = typeof ENVIRONMENT_IS_WASM_WORKER !== 'undefined' && ENVIRONMENT_IS_WASM_WORKER;
    if (isPthread || isWasmWorker) return;
    var isNode = globalThis.process && globalThis.process.versions && globalThis.process.versions.node && globalThis.process.type != 'renderer';
    async function loadPackage(metadata) {

      var PACKAGE_PATH = '';
      if (typeof window === 'object') {
        PACKAGE_PATH = window['encodeURIComponent'](window.location.pathname.substring(0, window.location.pathname.lastIndexOf('/')) + '/');
      } else if (typeof process === 'undefined' && typeof location !== 'undefined') {
        // web worker
        PACKAGE_PATH = encodeURIComponent(location.pathname.substring(0, location.pathname.lastIndexOf('/')) + '/');
      }
      var PACKAGE_NAME = 'web/wasm/band3d_tex.data';
      var REMOTE_PACKAGE_BASE = 'band3d_tex.data';
      var REMOTE_PACKAGE_NAME = Module['locateFile'] ? Module['locateFile'](REMOTE_PACKAGE_BASE, '') : REMOTE_PACKAGE_BASE;
      var REMOTE_PACKAGE_SIZE = metadata['remote_package_size'];

      async function fetchRemotePackage(packageName, packageSize) {
        if (isNode) {
          var contents = require('fs').readFileSync(packageName);
          return new Uint8Array(contents).buffer;
        }
        if (!Module['dataFileDownloads']) Module['dataFileDownloads'] = {};
        try {
          var response = await fetch(packageName);
        } catch (e) {
          throw new Error(`Network Error: ${packageName}`, {e});
        }
        if (!response.ok) {
          throw new Error(`${response.status}: ${response.url}`);
        }

        const chunks = [];
        const headers = response.headers;
        const total = Number(headers.get('Content-Length') || packageSize);
        let loaded = 0;

        Module['setStatus'] && Module['setStatus']('Downloading data...');
        const reader = response.body.getReader();

        while (1) {
          var {done, value} = await reader.read();
          if (done) break;
          chunks.push(value);
          loaded += value.length;
          Module['dataFileDownloads'][packageName] = {loaded, total};

          let totalLoaded = 0;
          let totalSize = 0;

          for (const download of Object.values(Module['dataFileDownloads'])) {
            totalLoaded += download.loaded;
            totalSize += download.total;
          }

          Module['setStatus'] && Module['setStatus'](`Downloading data... (${totalLoaded}/${totalSize})`);
        }

        const packageData = new Uint8Array(chunks.map((c) => c.length).reduce((a, b) => a + b, 0));
        let offset = 0;
        for (const chunk of chunks) {
          packageData.set(chunk, offset);
          offset += chunk.length;
        }
        return packageData.buffer;
      }

      var fetchPromise;
      var fetched = Module['getPreloadedPackage'] && Module['getPreloadedPackage'](REMOTE_PACKAGE_NAME, REMOTE_PACKAGE_SIZE);

      if (!fetched) {
        // Note that we don't use await here because we want to execute the
        // the rest of this function immediately.
        fetchPromise = fetchRemotePackage(REMOTE_PACKAGE_NAME, REMOTE_PACKAGE_SIZE);
      }

    async function runWithFS(Module) {

      function assert(check, msg) {
        if (!check) throw new Error(msg);
      }
Module['FS_createPath']("/", "assets", true, true);
Module['FS_createPath']("/assets", "band3d", true, true);
Module['FS_createPath']("/assets/band3d", "tex", true, true);

      async function processPackageData(arrayBuffer) {
        assert(arrayBuffer, 'Loading data file failed.');
        assert(arrayBuffer.constructor.name === ArrayBuffer.name, 'bad input to processPackageData ' + arrayBuffer.constructor.name);
        var byteArray = new Uint8Array(arrayBuffer);
        var curr;
        // Reuse the bytearray from the XHR as the source for file reads.
          for (var file of metadata['files']) {
            var name = file['filename'];
            var data = byteArray.subarray(file['start'], file['end']);
            // canOwn this data in the filesystem, it is a slice into the heap that will never change
        Module['FS_createDataFile'](name, null, data, true, true, true);
          }
          Module['removeRunDependency']('datafile_web/wasm/band3d_tex.data');
      }
      Module['addRunDependency']('datafile_web/wasm/band3d_tex.data');

      if (!Module['preloadResults']) Module['preloadResults'] = {};

      Module['preloadResults'][PACKAGE_NAME] = {fromCache: false};
      if (!fetched) {
        fetched = await fetchPromise;
      }
      await processPackageData(fetched);

    }
    // Detect whether the module JS file has already been loaded.
    if (Module['FS_createPath']) {
      runWithFS(Module);
    } else {
      if (!Module['preRun']) Module['preRun'] = [];
      Module['preRun'].push(runWithFS); // FS is not initialized yet, wait for it
    }

    }
    loadPackage({"files": [{"filename": "/assets/band3d/tex/2_band_bassist_2_63366cebt796a8.png", "start": 0, "end": 14315}, {"filename": "/assets/band3d/tex/2_band_bassist_2_a1dece2ft30b35.png", "start": 14315, "end": 14421}, {"filename": "/assets/band3d/tex/2_band_bassist_2_a1dece2ft8935a.png", "start": 14421, "end": 14522}, {"filename": "/assets/band3d/tex/2_band_bassist_2_a1dece2ftbc5bc.png", "start": 14522, "end": 14626}, {"filename": "/assets/band3d/tex/2_band_bassist_2_bbf44e33tb60e6.png", "start": 14626, "end": 31046}, {"filename": "/assets/band3d/tex/2_band_bassist_2_fffc7e7et59c78.png", "start": 31046, "end": 32117}, {"filename": "/assets/band3d/tex/2_band_drummer_2_92a22514t3a502.png", "start": 32117, "end": 56957}, {"filename": "/assets/band3d/tex/3_band_drummer_3_66c41d3dtdcc3c.png", "start": 56957, "end": 71973}, {"filename": "/assets/band3d/tex/3_band_drummer_3_92a22514t3a502.png", "start": 71973, "end": 96813}, {"filename": "/assets/band3d/tex/3_band_drummer_3_a5d46510t29957.png", "start": 96813, "end": 117756}, {"filename": "/assets/band3d/tex/4_band_bassist_4_2c1d58ebt3a502.png", "start": 117756, "end": 129265}, {"filename": "/assets/band3d/tex/4_band_bassist_4_8a6a535ft626cc.png", "start": 129265, "end": 129780}, {"filename": "/assets/band3d/tex/4_band_bassist_4_b9b41a49t1f494.png", "start": 129780, "end": 136519}, {"filename": "/assets/band3d/tex/4_band_bassist_4_d5831a3ct626cc.png", "start": 136519, "end": 181303}, {"filename": "/assets/band3d/tex/4_band_drummer_4_21d91528tf9f79.png", "start": 181303, "end": 208244}, {"filename": "/assets/band3d/tex/4_band_drummer_4_92a22514t3a502.png", "start": 208244, "end": 233084}, {"filename": "/assets/band3d/tex/_band_vocalist_3_43c5bc60tbf6a9.png", "start": 233084, "end": 237837}, {"filename": "/assets/band3d/tex/_band_vocalist_4_66c41d3dtb5cb9.png", "start": 237837, "end": 238682}, {"filename": "/assets/band3d/tex/_band_vocalist_4_a5d46510t5b6fd.png", "start": 238682, "end": 260603}, {"filename": "/assets/band3d/tex/_band_vocalist_4_ef11cefct5a6bf.png", "start": 260603, "end": 261461}, {"filename": "/assets/band3d/tex/band_guitarist_2_9070b201t08361.png", "start": 261461, "end": 262950}, {"filename": "/assets/band3d/tex/band_guitarist_2_cca36f90t62f0f.png", "start": 262950, "end": 263368}, {"filename": "/assets/band3d/tex/band_guitarist_4_3578f541t74d68.png", "start": 263368, "end": 264491}, {"filename": "/assets/band3d/tex/bassist_2_atlas.hair", "start": 264491, "end": 264503}, {"filename": "/assets/band3d/tex/bassist_2_atlas.inst", "start": 264503, "end": 264757}, {"filename": "/assets/band3d/tex/bassist_2_atlas.png", "start": 264757, "end": 920298}, {"filename": "/assets/band3d/tex/bassist_2_far.hair", "start": 920298, "end": 920308}, {"filename": "/assets/band3d/tex/bassist_2_far.inst", "start": 920308, "end": 920553}, {"filename": "/assets/band3d/tex/bassist_2_far.png", "start": 920553, "end": 970736}, {"filename": "/assets/band3d/tex/bassist_3_atlas.hair", "start": 970736, "end": 970750}, {"filename": "/assets/band3d/tex/bassist_3_atlas.inst", "start": 970750, "end": 970822}, {"filename": "/assets/band3d/tex/bassist_3_atlas.png", "start": 970822, "end": 1579653}, {"filename": "/assets/band3d/tex/bassist_3_far.hair", "start": 1579653, "end": 1579667}, {"filename": "/assets/band3d/tex/bassist_3_far.inst", "start": 1579667, "end": 1579715}, {"filename": "/assets/band3d/tex/bassist_3_far.png", "start": 1579715, "end": 1633269}, {"filename": "/assets/band3d/tex/bassist_4_atlas.hair", "start": 1633269, "end": 1633296}, {"filename": "/assets/band3d/tex/bassist_4_atlas.inst", "start": 1633296, "end": 1633325}, {"filename": "/assets/band3d/tex/bassist_4_atlas.png", "start": 1633325, "end": 2054756}, {"filename": "/assets/band3d/tex/bassist_4_far.hair", "start": 2054756, "end": 2054782}, {"filename": "/assets/band3d/tex/bassist_4_far.inst", "start": 2054782, "end": 2054809}, {"filename": "/assets/band3d/tex/bassist_4_far.png", "start": 2054809, "end": 2099064}, {"filename": "/assets/band3d/tex/bassist_5_atlas.hair", "start": 2099064, "end": 2099090}, {"filename": "/assets/band3d/tex/bassist_5_atlas.inst", "start": 2099090, "end": 2099119}, {"filename": "/assets/band3d/tex/bassist_5_atlas.png", "start": 2099119, "end": 2968284}, {"filename": "/assets/band3d/tex/bassist_5_far.hair", "start": 2968284, "end": 2968309}, {"filename": "/assets/band3d/tex/bassist_5_far.inst", "start": 2968309, "end": 2968336}, {"filename": "/assets/band3d/tex/bassist_5_far.png", "start": 2968336, "end": 3045536}, {"filename": "/assets/band3d/tex/bassist_atlas.hair", "start": 3045536, "end": 3045550}, {"filename": "/assets/band3d/tex/bassist_atlas.inst", "start": 3045550, "end": 3045600}, {"filename": "/assets/band3d/tex/bassist_atlas.png", "start": 3045600, "end": 4016926}, {"filename": "/assets/band3d/tex/bassist_band_bassist_15f0daec.png", "start": 4016926, "end": 4017119}, {"filename": "/assets/band3d/tex/bassist_far.hair", "start": 4017119, "end": 4017132}, {"filename": "/assets/band3d/tex/bassist_far.inst", "start": 4017132, "end": 4017179}, {"filename": "/assets/band3d/tex/bassist_far.png", "start": 4017179, "end": 4091639}, {"filename": "/assets/band3d/tex/bassistf_band_bassist_15f0daec.png", "start": 4091639, "end": 4091832}, {"filename": "/assets/band3d/tex/drummer_2_atlas.hair", "start": 4091832, "end": 4091848}, {"filename": "/assets/band3d/tex/drummer_2_atlas.inst", "start": 4091848, "end": 4091978}, {"filename": "/assets/band3d/tex/drummer_2_atlas.png", "start": 4091978, "end": 5073289}, {"filename": "/assets/band3d/tex/drummer_2_far.hair", "start": 5073289, "end": 5073301}, {"filename": "/assets/band3d/tex/drummer_2_far.inst", "start": 5073301, "end": 5073401}, {"filename": "/assets/band3d/tex/drummer_2_far.png", "start": 5073401, "end": 5137022}, {"filename": "/assets/band3d/tex/drummer_3_atlas.hair", "start": 5137022, "end": 5137086}, {"filename": "/assets/band3d/tex/drummer_3_atlas.inst", "start": 5137086, "end": 5137216}, {"filename": "/assets/band3d/tex/drummer_3_atlas.png", "start": 5137216, "end": 5901468}, {"filename": "/assets/band3d/tex/drummer_3_far.hair", "start": 5901468, "end": 5901528}, {"filename": "/assets/band3d/tex/drummer_3_far.inst", "start": 5901528, "end": 5901628}, {"filename": "/assets/band3d/tex/drummer_3_far.png", "start": 5901628, "end": 5960167}, {"filename": "/assets/band3d/tex/drummer_4_atlas.inst", "start": 5960167, "end": 5960299}, {"filename": "/assets/band3d/tex/drummer_4_atlas.png", "start": 5960299, "end": 6684467}, {"filename": "/assets/band3d/tex/drummer_4_far.inst", "start": 6684467, "end": 6684566}, {"filename": "/assets/band3d/tex/drummer_4_far.png", "start": 6684566, "end": 6745169}, {"filename": "/assets/band3d/tex/drummer_atlas.hair", "start": 6745169, "end": 6745182}, {"filename": "/assets/band3d/tex/drummer_atlas.inst", "start": 6745182, "end": 6745311}, {"filename": "/assets/band3d/tex/drummer_atlas.png", "start": 6745311, "end": 7654056}, {"filename": "/assets/band3d/tex/drummer_band_drummer_4313a686.png", "start": 7654056, "end": 7668274}, {"filename": "/assets/band3d/tex/drummer_far.hair", "start": 7668274, "end": 7668288}, {"filename": "/assets/band3d/tex/drummer_far.inst", "start": 7668288, "end": 7668386}, {"filename": "/assets/band3d/tex/drummer_far.png", "start": 7668386, "end": 7726317}, {"filename": "/assets/band3d/tex/drummerf_band_drummer_4313a686.png", "start": 7726317, "end": 7727578}, {"filename": "/assets/band3d/tex/f_band_bassist_2_63366cebt796a8.png", "start": 7727578, "end": 7728907}, {"filename": "/assets/band3d/tex/f_band_bassist_2_a1dece2ft30b35.png", "start": 7728907, "end": 7729013}, {"filename": "/assets/band3d/tex/f_band_bassist_2_a1dece2ft8935a.png", "start": 7729013, "end": 7729114}, {"filename": "/assets/band3d/tex/f_band_bassist_2_a1dece2ftbc5bc.png", "start": 7729114, "end": 7729218}, {"filename": "/assets/band3d/tex/f_band_bassist_2_bbf44e33tb60e6.png", "start": 7729218, "end": 7730523}, {"filename": "/assets/band3d/tex/f_band_bassist_2_fffc7e7et59c78.png", "start": 7730523, "end": 7731594}, {"filename": "/assets/band3d/tex/f_band_bassist_4_2c1d58ebt3a502.png", "start": 7731594, "end": 7733212}, {"filename": "/assets/band3d/tex/f_band_bassist_4_8a6a535ft626cc.png", "start": 7733212, "end": 7733694}, {"filename": "/assets/band3d/tex/f_band_bassist_4_b9b41a49t1f494.png", "start": 7733694, "end": 7734909}, {"filename": "/assets/band3d/tex/f_band_bassist_4_d5831a3ct626cc.png", "start": 7734909, "end": 7737429}, {"filename": "/assets/band3d/tex/f_band_drummer_3_66c41d3dtdcc3c.png", "start": 7737429, "end": 7738369}, {"filename": "/assets/band3d/tex/f_band_drummer_3_a5d46510t29957.png", "start": 7738369, "end": 7740217}, {"filename": "/assets/band3d/tex/guitarist_2_atlas.hair", "start": 7740217, "end": 7740253}, {"filename": "/assets/band3d/tex/guitarist_2_atlas.inst", "start": 7740253, "end": 7740305}, {"filename": "/assets/band3d/tex/guitarist_2_atlas.png", "start": 7740305, "end": 8859441}, {"filename": "/assets/band3d/tex/guitarist_2_far.hair", "start": 8859441, "end": 8859477}, {"filename": "/assets/band3d/tex/guitarist_2_far.inst", "start": 8859477, "end": 8859527}, {"filename": "/assets/band3d/tex/guitarist_2_far.png", "start": 8859527, "end": 8935774}, {"filename": "/assets/band3d/tex/guitarist_3_atlas.hair", "start": 8935774, "end": 8935814}, {"filename": "/assets/band3d/tex/guitarist_3_atlas.inst", "start": 8935814, "end": 8936014}, {"filename": "/assets/band3d/tex/guitarist_3_atlas.png", "start": 8936014, "end": 9597442}, {"filename": "/assets/band3d/tex/guitarist_3_far.hair", "start": 9597442, "end": 9597476}, {"filename": "/assets/band3d/tex/guitarist_3_far.inst", "start": 9597476, "end": 9597654}, {"filename": "/assets/band3d/tex/guitarist_3_far.png", "start": 9597654, "end": 9630578}, {"filename": "/assets/band3d/tex/guitarist_4_atlas.hair", "start": 9630578, "end": 9630608}, {"filename": "/assets/band3d/tex/guitarist_4_atlas.inst", "start": 9630608, "end": 9630657}, {"filename": "/assets/band3d/tex/guitarist_4_atlas.png", "start": 9630657, "end": 10338154}, {"filename": "/assets/band3d/tex/guitarist_4_far.hair", "start": 10338154, "end": 10338180}, {"filename": "/assets/band3d/tex/guitarist_4_far.inst", "start": 10338180, "end": 10338230}, {"filename": "/assets/band3d/tex/guitarist_4_far.png", "start": 10338230, "end": 10402205}, {"filename": "/assets/band3d/tex/guitarist_5_atlas.hair", "start": 10402205, "end": 10402237}, {"filename": "/assets/band3d/tex/guitarist_5_atlas.inst", "start": 10402237, "end": 10402305}, {"filename": "/assets/band3d/tex/guitarist_5_atlas.png", "start": 10402305, "end": 11143076}, {"filename": "/assets/band3d/tex/guitarist_5_far.hair", "start": 11143076, "end": 11143100}, {"filename": "/assets/band3d/tex/guitarist_5_far.inst", "start": 11143100, "end": 11143161}, {"filename": "/assets/band3d/tex/guitarist_5_far.png", "start": 11143161, "end": 11207427}, {"filename": "/assets/band3d/tex/guitarist_atlas.hair", "start": 11207427, "end": 11207440}, {"filename": "/assets/band3d/tex/guitarist_atlas.inst", "start": 11207440, "end": 11207468}, {"filename": "/assets/band3d/tex/guitarist_atlas.png", "start": 11207468, "end": 11968457}, {"filename": "/assets/band3d/tex/guitarist_far.hair", "start": 11968457, "end": 11968471}, {"filename": "/assets/band3d/tex/guitarist_far.inst", "start": 11968471, "end": 11968496}, {"filename": "/assets/band3d/tex/guitarist_far.png", "start": 11968496, "end": 12030439}, {"filename": "/assets/band3d/tex/ist_2_band_guitarist_2_15f0daec.png", "start": 12030439, "end": 12030632}, {"filename": "/assets/band3d/tex/ist_2f_band_vocalist_2_d2791de0.png", "start": 12030632, "end": 12031880}, {"filename": "/assets/band3d/tex/ist_3_band_guitarist_3_02ce0905.png", "start": 12031880, "end": 12033391}, {"filename": "/assets/band3d/tex/ist_3_band_guitarist_3_079fb5a4.png", "start": 12033391, "end": 12065520}, {"filename": "/assets/band3d/tex/ist_3_band_guitarist_3_49c0b853.png", "start": 12065520, "end": 12090770}, {"filename": "/assets/band3d/tex/ist_3f_band_vocalist_3_88e8e5fa.png", "start": 12090770, "end": 12092121}, {"filename": "/assets/band3d/tex/ist_3f_band_vocalist_3_cee60886.png", "start": 12092121, "end": 12092975}, {"filename": "/assets/band3d/tex/ist_4_band_guitarist_4_80de5072.png", "start": 12092975, "end": 12094022}, {"filename": "/assets/band3d/tex/ist_4_band_guitarist_4_93f80e63.png", "start": 12094022, "end": 12107741}, {"filename": "/assets/band3d/tex/ist_4f_band_vocalist_4_69c69d3a.png", "start": 12107741, "end": 12109279}, {"filename": "/assets/band3d/tex/ist_5_band_guitarist_5_80de5072.png", "start": 12109279, "end": 12110326}, {"filename": "/assets/band3d/tex/ist_5_band_guitarist_5_e7c72fc9.png", "start": 12110326, "end": 12130400}, {"filename": "/assets/band3d/tex/list_2_band_vocalist_2_d2791de0.png", "start": 12130400, "end": 12148509}, {"filename": "/assets/band3d/tex/list_3_band_vocalist_3_88e8e5fa.png", "start": 12148509, "end": 12168669}, {"filename": "/assets/band3d/tex/list_3_band_vocalist_3_cee60886.png", "start": 12168669, "end": 12174904}, {"filename": "/assets/band3d/tex/list_4_band_vocalist_4_69c69d3a.png", "start": 12174904, "end": 12196877}, {"filename": "/assets/band3d/tex/mer_band_drummer_92a22514t3a502.png", "start": 12196877, "end": 12221717}, {"filename": "/assets/band3d/tex/mmer_2f_band_drummer_2_4313a686.png", "start": 12221717, "end": 12222978}, {"filename": "/assets/band3d/tex/mmer_2f_band_drummer_2_d1beff86.png", "start": 12222978, "end": 12225599}, {"filename": "/assets/band3d/tex/mmer_3f_band_drummer_3_4313a686.png", "start": 12225599, "end": 12226860}, {"filename": "/assets/band3d/tex/mmer_4f_band_drummer_4_4313a686.png", "start": 12226860, "end": 12228121}, {"filename": "/assets/band3d/tex/mmer_4f_band_drummer_4_47ea8b7a.png", "start": 12228121, "end": 12230335}, {"filename": "/assets/band3d/tex/mmer_4f_band_drummer_4_4fd50225.png", "start": 12230335, "end": 12230651}, {"filename": "/assets/band3d/tex/mmer_4f_band_drummer_4_b8c2d280.png", "start": 12230651, "end": 12231908}, {"filename": "/assets/band3d/tex/sist_2f_band_bassist_2_02ce0905.png", "start": 12231908, "end": 12233361}, {"filename": "/assets/band3d/tex/sist_2f_band_bassist_2_3a2ecf18.png", "start": 12233361, "end": 12234385}, {"filename": "/assets/band3d/tex/sist_3f_band_bassist_3_2c8ae6fb.png", "start": 12234385, "end": 12235022}, {"filename": "/assets/band3d/tex/ssist_2_band_bassist_2_02ce0905.png", "start": 12235022, "end": 12236475}, {"filename": "/assets/band3d/tex/ssist_2_band_bassist_2_3a2ecf18.png", "start": 12236475, "end": 12238101}, {"filename": "/assets/band3d/tex/ssist_3_band_bassist_3_2c8ae6fb.png", "start": 12238101, "end": 12240085}, {"filename": "/assets/band3d/tex/ssist_3_band_bassist_3_8e9ef88b.png", "start": 12240085, "end": 12252328}, {"filename": "/assets/band3d/tex/st_2f_band_guitarist_2_15f0daec.png", "start": 12252328, "end": 12252521}, {"filename": "/assets/band3d/tex/st_3f_band_guitarist_3_02ce0905.png", "start": 12252521, "end": 12254032}, {"filename": "/assets/band3d/tex/st_3f_band_guitarist_3_49c0b853.png", "start": 12254032, "end": 12256541}, {"filename": "/assets/band3d/tex/st_4f_band_guitarist_4_80de5072.png", "start": 12256541, "end": 12256708}, {"filename": "/assets/band3d/tex/st_4f_band_guitarist_4_93f80e63.png", "start": 12256708, "end": 12258188}, {"filename": "/assets/band3d/tex/st_5f_band_guitarist_5_80de5072.png", "start": 12258188, "end": 12258355}, {"filename": "/assets/band3d/tex/st_5f_band_guitarist_5_e7c72fc9.png", "start": 12258355, "end": 12260174}, {"filename": "/assets/band3d/tex/ummer_2_band_drummer_2_4313a686.png", "start": 12260174, "end": 12274392}, {"filename": "/assets/band3d/tex/ummer_2_band_drummer_2_d1beff86.png", "start": 12274392, "end": 12313964}, {"filename": "/assets/band3d/tex/ummer_3_band_drummer_3_4313a686.png", "start": 12313964, "end": 12328182}, {"filename": "/assets/band3d/tex/ummer_4_band_drummer_4_4313a686.png", "start": 12328182, "end": 12342400}, {"filename": "/assets/band3d/tex/ummer_4_band_drummer_4_47ea8b7a.png", "start": 12342400, "end": 12368084}, {"filename": "/assets/band3d/tex/ummer_4_band_drummer_4_4fd50225.png", "start": 12368084, "end": 12369370}, {"filename": "/assets/band3d/tex/ummer_4_band_drummer_4_b8c2d280.png", "start": 12369370, "end": 12381772}, {"filename": "/assets/band3d/tex/vocalist_2_atlas.hair", "start": 12381772, "end": 12381788}, {"filename": "/assets/band3d/tex/vocalist_2_atlas.inst", "start": 12381788, "end": 12381838}, {"filename": "/assets/band3d/tex/vocalist_2_atlas.png", "start": 12381838, "end": 13267357}, {"filename": "/assets/band3d/tex/vocalist_2_far.hair", "start": 13267357, "end": 13267369}, {"filename": "/assets/band3d/tex/vocalist_2_far.inst", "start": 13267369, "end": 13267417}, {"filename": "/assets/band3d/tex/vocalist_2_far.png", "start": 13267417, "end": 13334278}, {"filename": "/assets/band3d/tex/vocalist_3_atlas.hair", "start": 13334278, "end": 13334304}, {"filename": "/assets/band3d/tex/vocalist_3_atlas.inst", "start": 13334304, "end": 13334354}, {"filename": "/assets/band3d/tex/vocalist_3_atlas.png", "start": 13334354, "end": 14010902}, {"filename": "/assets/band3d/tex/vocalist_3_far.hair", "start": 14010902, "end": 14010925}, {"filename": "/assets/band3d/tex/vocalist_3_far.inst", "start": 14010925, "end": 14010974}, {"filename": "/assets/band3d/tex/vocalist_3_far.png", "start": 14010974, "end": 14048241}, {"filename": "/assets/band3d/tex/vocalist_4_atlas.hair", "start": 14048241, "end": 14048305}, {"filename": "/assets/band3d/tex/vocalist_4_atlas.inst", "start": 14048305, "end": 14048354}, {"filename": "/assets/band3d/tex/vocalist_4_atlas.png", "start": 14048354, "end": 15068280}, {"filename": "/assets/band3d/tex/vocalist_4_far.hair", "start": 15068280, "end": 15068338}, {"filename": "/assets/band3d/tex/vocalist_4_far.inst", "start": 15068338, "end": 15068388}, {"filename": "/assets/band3d/tex/vocalist_4_far.png", "start": 15068388, "end": 15132624}, {"filename": "/assets/band3d/tex/vocalist_atlas.hair", "start": 15132624, "end": 15132650}, {"filename": "/assets/band3d/tex/vocalist_atlas.inst", "start": 15132650, "end": 15132680}, {"filename": "/assets/band3d/tex/vocalist_atlas.png", "start": 15132680, "end": 15806808}, {"filename": "/assets/band3d/tex/vocalist_far.hair", "start": 15806808, "end": 15806820}, {"filename": "/assets/band3d/tex/vocalist_far.inst", "start": 15806820, "end": 15806834}, {"filename": "/assets/band3d/tex/vocalist_far.png", "start": 15806834, "end": 15873527}], "remote_package_size": 15873527});

  })();
