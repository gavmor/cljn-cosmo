(ns leiningen.cosmo.sysroot
  "Cross-compile target-side static runtime and opt-in capability archives into .cosmo-sysroot
  (replaces scripts/patch-vendor.py, scripts/build_runtime.py, and scripts/build-{sysroot,net,json}.sh)."
  (:require [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [leiningen.cosmo.fetch :as fetch])
  (:import [java.io File]
           [java.util.concurrent Executors Callable]))

(def jank-includes
  ["include/cpp"
   "third-party/nanobench/include"
   "third-party/folly"
   "third-party/bdwgc/include"
   "third-party/immer"
   "third-party/zip/src"
   "third-party/cpptrace/include"
   "third-party/boost-preprocessor/include"
   "third-party/boost-multiprecision/include"
   "third-party/boost-process/include"
   "third-party/stduuid/include"
   "third-party/json/include"])

(def jank-defs
  ["-DJANK_VERSION=\"jank-0.1-alpha\""
   "-DJANK_RESOURCE_DIR=\"../lib/jank/0.1\""
   "-DGC_THREADS"
   "-DPOINTER_MASK=0x0000FFFFFFFFFFFF"
   "-DIMMER_HAS_LIBGC=1"
   "-DIMMER_TAGGED_NODE=0"
   "-DHAVE_CXX14=1"
   "-DFOLLY_HAVE_JEMALLOC=0"
   "-DFOLLY_HAVE_TCMALLOC=0"
   "-DFOLLY_ASSUME_NO_JEMALLOC=1"
   "-DFOLLY_ASSUME_NO_TCMALLOC=1"
   "-DCPPTRACE_STATIC_DEFINE"
   "-DJANK_CLANG_MAJOR_VERSION=\"23\""
   "-DNDEBUG"])

(def heavy-tus #{"math.cpp" "range.cpp"})

(defn- resolve-tool [^File root env-key default-name]
  (or (System/getenv env-key)
      (let [{:keys [exit out]} (sh/sh "which" default-name)]
        (when (zero? exit) (str/trim out)))
      (let [fallback (io/file root ".toolchain/cosmocc/bin" default-name)]
        (when (.canExecute fallback) (.getAbsolutePath fallback)))
      (throw (ex-info (str "Required tool not found: " default-name " (run `mise install`)") {}))))

(defn- run-cmd! [cmd & [env-map]]
  (let [args (if env-map (concat cmd [:env (merge (into {} (System/getenv)) env-map)]) cmd)
        {:keys [exit out err]} (apply sh/sh args)]
    (when-not (zero? exit)
      (throw (ex-info (str "Command failed (" exit "): " (str/join " " cmd) "\n" out err)
                      {:cmd cmd :exit exit})))
    out))

(defn extract-cmake-list
  "Pull .cpp/.c paths out of the parenthesised CMake block after anchor."
  [cmake-text anchor]
  (let [i (.indexOf ^String cmake-text ^String anchor)]
    (when (neg? i)
      (throw (ex-info (str "Anchor not found in CMakeLists: " anchor) {})))
    (let [j (.indexOf ^String cmake-text "(" i)]
      (loop [k j depth 0]
        (let [ch (.charAt ^String cmake-text k)
              d (cond (= ch \() (inc depth)
                      (= ch \)) (dec depth)
                      :else depth)]
          (if (zero? d)
            (let [block (-> (subs cmake-text j k)
                            (str/replace #"#.*" ""))]
              (vec (re-seq #"[\w./+-]+\.(?:cpp|c)\b" block)))
            (recur (inc k) d)))))))

(defn- patch-file! [^File f guard-str replace-pairs label]
  (when (.isFile f)
    (let [s (slurp f)]
      (when-not (and guard-str (str/includes? s guard-str))
        (let [s2 (reduce (fn [acc [old new]] (str/replace acc old new)) s replace-pairs)]
          (when-not (= s s2)
            (spit f s2)
            (println "patched" label)))))))

(defn patch-vendor!
  "Apply idempotent Cosmopolitan compatibility patches to vendored clojurenative."
  [^File cr]
  (patch-file! (io/file cr "third-party/cpptrace/src/platform/platform.hpp")
               "__COSMOPOLITAN__"
               [["#elif defined(__linux)" "#elif defined(__linux) || defined(__COSMOPOLITAN__)"]]
               "cpptrace platform.hpp")
  (patch-file! (io/file cr "include/cpp/jank/runtime/core.hpp")
               "using delay_ref"
               [["    using atom_ref = oref<struct atom>;"
                 "    using atom_ref = oref<struct atom>;\n    using delay_ref = oref<struct delay>;"]]
               "jank runtime/core.hpp (delay_ref)")
  (patch-file! (io/file cr "src/cpp/jank/util/environment.cpp")
               "__COSMOPOLITAN__"
               [["#elif defined(__linux__)" "#elif defined(__linux__) || defined(__COSMOPOLITAN__)"]]
               "jank util/environment.cpp (process_path)")
  (patch-file! (io/file cr "third-party/folly/folly/lang/SafeAssert.cpp")
               nil
               [["constexpr std::pair<int, const char*> errors[]"
                 "const std::pair<int, const char*> errors[]"]]
               "folly SafeAssert.cpp (constexpr errors)")
  (patch-file! (io/file cr "src/cpp/jank/runtime/core.cpp")
               "__COSMOPOLITAN__"
               [["      if constexpr(jtl::current_platform != jtl::platform::macos_like)\n      {\n        GC_stack_base sb{};\n        GC_get_stack_base(&sb);\n        GC_register_my_thread(&sb);\n      }"
                 "#ifndef __COSMOPOLITAN__\n      if constexpr(jtl::current_platform != jtl::platform::macos_like)\n      {\n        GC_stack_base sb{};\n        GC_get_stack_base(&sb);\n        GC_register_my_thread(&sb);\n      }\n#endif"]
                ["        if constexpr(jtl::current_platform != jtl::platform::macos_like)\n        {\n          GC_unregister_my_thread();\n        }"
                 "#ifndef __COSMOPOLITAN__\n        if constexpr(jtl::current_platform != jtl::platform::macos_like)\n        {\n          GC_unregister_my_thread();\n        }\n#endif"]]
               "jank runtime/core.cpp (GC thread registration)")
  (patch-file! (io/file cr "src/cpp/jank/codegen/api.cpp")
               nil
               [["    trans.assoc_in_place(va_arg(args, jank::runtime::object *),\n                         /* NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) */\n                         va_arg(args, jank::runtime::object *));"
                 "    auto *const k{ va_arg(args, jank::runtime::object *) };\n    auto *const v{ va_arg(args, jank::runtime::object *) };\n    trans.assoc_in_place(k, v);"]]
               "codegen/api.cpp (va_arg evaluation order)")
  (patch-file! (io/file cr "src/cpp/jank/c_api.cpp")
               nil
               [["      trans.assoc_in_place(reinterpret_cast<object *>(va_arg(args, jank_object_ref)),\n                           /* NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) */\n                           reinterpret_cast<object *>(va_arg(args, jank_object_ref)));"
                 "      auto *const k{ reinterpret_cast<object *>(va_arg(args, jank_object_ref)) };\n      auto *const v{ reinterpret_cast<object *>(va_arg(args, jank_object_ref)) };\n      trans.assoc_in_place(k, v);"]]
               "c_api.cpp (va_arg evaluation order)")
  (let [gc-priv (io/file cr "third-party/bdwgc/include/private/gc_priv.h")]
    (when (.isFile gc-priv)
      (let [s (-> (slurp gc-priv)
                  (str/replace "#ifndef SIGRTMIN\n#define SIGRTMIN 34 /* COSMO_SIGRTMIN_FALLBACK */\n#endif\n" ""))]
        (if-not (str/includes? s "COSMO_SIG_SUSPEND_FALLBACK")
          (do (spit gc-priv (str "#define SIG_SUSPEND SIGUSR1 /* COSMO_SIG_SUSPEND_FALLBACK */\n" s))
              (println "patched bdwgc gc_priv.h (SIG_SUSPEND=SIGUSR1)"))
          (spit gc-priv s)))))
  (patch-file! (io/file cr "include/cpp/jank/read/reparse.hpp")
               "using persistent_hash_map_ref"
               [["  using persistent_vector_sequence_ref = oref<struct persistent_vector_sequence>;"
                 "  using persistent_vector_sequence_ref = oref<struct persistent_vector_sequence>;\n  using persistent_array_map_ref = oref<struct persistent_array_map>;\n  using persistent_hash_map_ref = oref<struct persistent_hash_map>;"]]
               "jank read/reparse.hpp (map ref aliases)"))

(defn- runtime-sources [^File root ^File cr]
  (let [cmake (slurp (io/file cr "CMakeLists.txt"))
        folly (slurp (io/file cr "cmake/dependency/folly.cmake"))
        rel (->> (concat (extract-cmake-list cmake "add_library(\n  jank_common_lib STATIC")
                         (extract-cmake-list cmake "add_library(\n  jank_static_lib STATIC")
                         (extract-cmake-list folly "set(\n  folly_sources")
                         ["third-party/nanobench/src/nanobench.cpp"
                          "third-party/zip/src/zip.c"])
                 (remove #(= % "third-party/folly/folly/concurrency/CacheLocality.cpp"))
                 distinct
                 (map #(io/file cr %)))
        all (conj (vec rel) (io/file root "cpp/cache_locality_stub.cpp"))
        missing (filter #(not (.isFile ^File %)) all)]
    (when (seq missing)
      (throw (ex-info (str "Missing runtime sources (submodules fetched?):\n"
                           (str/join "\n" (map #(.getAbsolutePath ^File %) missing))) {})))
    all))

(defn- obj-for-src [^File root ^File cr ^File objdir ^File src]
  (let [sp (.toPath (.getCanonicalFile src))
        crp (.toPath (.getCanonicalFile cr))
        rp (.toPath (.getCanonicalFile root))
        rel (str (if (.startsWith sp crp) (.relativize crp sp) (.relativize rp sp)))]
    (io/file objdir (str (str/replace rel "/" "__") ".o"))))

(defn- compile-runtime-tu [^File root ^File cr ^File objdir cc cxx opt ^File src]
  (let [obj (obj-for-src root cr objdir src)
        aarch-obj (io/file objdir ".aarch64" (.getName obj))]
    (if (and (.isFile obj) (.isFile aarch-obj) (>= (.lastModified obj) (.lastModified src)))
      {:obj obj :ok? true :log "cached"}
      (let [eff-opt (if (and (heavy-tus (.getName src)) (not= opt "-O0")) "-O0" opt)
            c? (str/ends-with? (.getName src) ".c")
            extra (remove str/blank? (str/split (or (System/getenv "EXTRA_CXXFLAGS") "") #"\s+"))
            base-flags (cond-> [eff-opt "-ffunction-sections" "-fdata-sections" "-w" "-fno-common"]
                         (seq extra) (into extra)
                         (not c?) (into ["-std=gnu++20" "-frtti" "-fexceptions"
                                         "-include" (.getAbsolutePath (io/file root "cpp/cosmo_shim.hpp"))])
                         true (into jank-defs)
                         true (conj (str "-I" (.getAbsolutePath (io/file root "cpp/stubs"))))
                         true (into (map #(str "-I" (.getAbsolutePath (io/file cr %))) jank-includes))
                         true (into ["-c" (.getAbsolutePath src) "-o"]))
            tmpdir (or (System/getenv "TMPDIR") (.getAbsolutePath (io/file root "target/tmp")))
            _ (.mkdirs (io/file tmpdir))
            env (merge (into {} (System/getenv)) {"TMPDIR" tmpdir})]
        (if (seq (System/getenv "SEQUENTIAL"))
          (let [bindir (.getParentFile (io/file cxx))]
            (loop [archs [["x86_64" obj] ["aarch64" aarch-obj]] logs []]
              (if-let [[arch ^File out] (first archs)]
                (do
                  (.mkdirs (.getParentFile out))
                  (let [wrapper (.getAbsolutePath (io/file bindir (str arch "-unknown-cosmo-" (if c? "cc" "c++"))))
                        cmd (into [wrapper "-U__linux__"] (conj base-flags (.getAbsolutePath out)))
                        {:keys [exit out err]} (apply sh/sh (concat cmd [:env env]))]
                    (if (zero? exit)
                      (recur (rest archs) (conj logs (str out err)))
                      {:obj obj :ok? false :log (let [s (apply str (conj logs (str out err)))]
                                                  (subs s (max 0 (- (count s) 4000))))})))
                {:obj obj :ok? true :log ""})))
          (let [cmd (into [(if c? cc cxx)] (conj base-flags (.getAbsolutePath obj)))
                {:keys [exit out err]} (apply sh/sh (concat cmd [:env env]))
                combined (str out err)]
            {:obj obj :ok? (zero? exit) :log (subs combined (max 0 (- (count combined) 4000)))}))))))

(defn build-runtime! [^File root ^File sysroot ^File cr]
  (let [objdir (io/file sysroot "obj")
        libdir (io/file sysroot "lib")
        cc (resolve-tool root "COSMOCC" "cosmocc")
        cxx (resolve-tool root "COSMOCXX" "cosmoc++")
        ar (resolve-tool root "COSMOAR" "cosmoar")
        opt (or (System/getenv "JANK_COSMO_OPT") "-Os")
        jobs (Integer/parseInt (or (System/getenv "JOBS")
                                   (str (.availableProcessors (Runtime/getRuntime)))))
        srcs (runtime-sources root cr)]
    (.mkdirs objdir)
    (.mkdirs libdir)
    (println (format "runtime: %d TUs, %s %s, -j%d" (count srcs) cxx opt jobs))
    (let [pool (Executors/newFixedThreadPool jobs)
          futs (mapv (fn [src]
                       (.submit pool ^Callable #(assoc (compile-runtime-tu root cr objdir cc cxx opt src) :src src)))
                     srcs)
          results (try (mapv #(.get %) futs) (finally (.shutdown pool)))
          objs (atom [])
          failures (atom [])]
      (doseq [[idx {:keys [obj ok? log src]}] (map-indexed vector results)]
        (if ok?
          (do (swap! objs conj obj)
              (when-not (= log "cached")
                (println (format "[%d/%d] %s" (inc idx) (count srcs) (.getName ^File obj)))))
          (do (swap! failures conj {:src src :obj obj :log log})
              (println (format "[%d/%d] FAILED %s\n%s" (inc idx) (count srcs) (.getName ^File obj) log)))))
      (let [still (atom [])]
        (doseq [{:keys [src obj]} @failures]
          (println "retrying" (.getName ^File obj) "at -O0")
          (let [{:keys [ok? log]} (compile-runtime-tu root cr objdir cc cxx "-O0" src)]
            (if ok? (swap! objs conj obj) (swap! still conj [obj log]))))
        (when (seq @still)
          (throw (ex-info (str (count @still) " runtime TU(s) failed") {}))))
      (let [lib (io/file libdir "libjank-static-runtime.a")
            aarch-lib (io/file libdir ".aarch64/libjank-static-runtime.a")]
        (.delete lib)
        (.delete aarch-lib)
        (run-cmd! (into [ar "qc" (.getAbsolutePath lib)] (map #(.getAbsolutePath ^File %) @objs)))
        (println (format "built %s (%d KiB, %d objects)"
                         (.getAbsolutePath lib) (quot (.length lib) 1024) (count @objs)))))))

(defn build-base-sysroot! [^File root]
  (let [sysroot (io/file (or (System/getenv "SYSROOT") (.getAbsolutePath (io/file root ".cosmo-sysroot"))))
        jank-src (io/file (or (System/getenv "JANK_SRC_DIR") (.getAbsolutePath (io/file root "vendor/clojurenative"))))
        cr (io/file jank-src "compiler+runtime")
        cc (resolve-tool root "COSMOCC" "cosmocc")
        cxx (resolve-tool root "COSMOCXX" "cosmoc++")
        ar (resolve-tool root "COSMOAR" "cosmoar")
        force? (= "1" (System/getenv "FORCE"))
        nproc (str (.availableProcessors (Runtime/getRuntime)))]
    (.mkdirs (io/file sysroot "lib/.aarch64"))
    (.mkdirs (io/file root "target/tmp"))
    (println "cosmoc++:" cxx)
    (patch-vendor! cr)
    ;; 1. bdwgc
    (when (or force? (not (.isFile (io/file sysroot "lib/libgc.a"))))
      (println "==> bdwgc")
      (let [bdir (.getAbsolutePath (io/file root "target/bdwgc-build"))]
        (run-cmd! ["cmake" "-S" (.getAbsolutePath (io/file cr "third-party/bdwgc")) "-B" bdir
                   (str "-DCMAKE_C_COMPILER=" cc) (str "-DCMAKE_CXX_COMPILER=" cxx)
                   (str "-DCMAKE_AR=" ar) "-DCMAKE_RANLIB=/bin/true"
                   (str "-DCMAKE_C_COMPILER_AR=" ar) (str "-DCMAKE_CXX_COMPILER_AR=" ar)
                   "-DCMAKE_C_COMPILER_RANLIB=/bin/true" "-DCMAKE_CXX_COMPILER_RANLIB=/bin/true"
                   "-DCMAKE_BUILD_TYPE=Release" "-DBUILD_SHARED_LIBS=OFF"
                   "-DGC_BUILD_SHARED_LIBS=OFF" "-Denable_cplusplus=ON" "-Dbuild_cord=OFF"
                   "-Denable_docs=OFF" "-Denable_threads=ON" "-Denable_threads_discovery=OFF"
                   "-Denable_parallel_mark=OFF" "-Denable_large_config=ON"
                   "-Denable_throw_bad_alloc_library=ON"
                   "-DCMAKE_C_FLAGS=-w -DPOINTER_MASK=0x0000FFFFFFFFFFFF"
                   "-DCMAKE_CXX_FLAGS=-w -DPOINTER_MASK=0x0000FFFFFFFFFFFF"])
        (run-cmd! ["cmake" "--build" bdir (str "-j" nproc) "--target" "gc" "gctba"])
        (doseq [lib ["libgc.a" "libgctba.a"]]
          (io/copy (io/file bdir lib) (io/file sysroot "lib" lib))
          (io/copy (io/file bdir ".aarch64" lib) (io/file sysroot "lib/.aarch64" lib)))))
    ;; 2. cpptrace subset
    (when (or force? (not (.isFile (io/file sysroot "lib/libcpptrace.a"))))
      (println "==> cpptrace (subset)")
      (let [objdir (io/file root "target/cpptrace-obj")
            _ (.mkdirs objdir)
            srcs ["src/cpptrace.cpp" "src/ctrace.cpp" "src/exceptions.cpp" "src/formatting.cpp"
                  "src/from_current.cpp" "src/logging.cpp" "src/options.cpp" "src/utils.cpp"
                  "src/prune_symbol.cpp" "src/demangle/demangle_with_cxxabi.cpp"
                  "src/binary/safe_dl.cpp" "src/snippets/snippet.cpp"
                  "src/symbols/symbols_core.cpp" "src/symbols/symbols_with_nothing.cpp"
                  "src/unwind/unwind_with_unwind.cpp"
                  "src/utils/io/file.cpp" "src/utils/io/memory_file_view.cpp"
                  "src/utils/error.cpp" "src/utils/microfmt.cpp" "src/utils/replace_all.cpp"
                  "src/utils/string_view.cpp" "src/utils/utils.cpp"
                  "src/platform/memory_mapping.cpp"]
            objs (mapv (fn [rel]
                         (let [obj (io/file objdir (str (str/replace rel "/" "_") ".o"))]
                           (run-cmd! [cxx "-std=c++20" "-O1" "-w"
                                      "-DCPPTRACE_STATIC_DEFINE" "-DCPPTRACE_NO_STD_FORMAT"
                                      "-DCPPTRACE_GET_SYMBOLS_WITH_NOTHING" "-DCPPTRACE_UNWIND_WITH_UNWIND"
                                      "-DCPPTRACE_DEMANGLE_WITH_CXXABI"
                                      (str "-I" (.getAbsolutePath (io/file cr "third-party/cpptrace/include")))
                                      (str "-I" (.getAbsolutePath (io/file cr "third-party/cpptrace/src")))
                                      "-c" (.getAbsolutePath (io/file cr "third-party/cpptrace" rel))
                                      "-o" (.getAbsolutePath obj)])
                           obj))
                       srcs)
            stub-obj (io/file objdir "cpptrace_stubs.o")]
        (run-cmd! [cxx "-std=c++20" "-O1" "-w" "-DCPPTRACE_STATIC_DEFINE"
                   (str "-I" (.getAbsolutePath (io/file cr "third-party/cpptrace/include")))
                   "-c" (.getAbsolutePath (io/file root "cpp/cpptrace_stubs.cpp"))
                   "-o" (.getAbsolutePath stub-obj)])
        (.delete (io/file sysroot "lib/libcpptrace.a"))
        (.delete (io/file sysroot "lib/.aarch64/libcpptrace.a"))
        (run-cmd! (into [ar "qc" (.getAbsolutePath (io/file sysroot "lib/libcpptrace.a"))]
                        (map #(.getAbsolutePath ^File %) (conj objs stub-obj))))))
    ;; 3. jank static runtime
    (println "==> jank static runtime")
    (build-runtime! root sysroot cr)))

(defn build-net! [^File root]
  (let [sysroot (io/file (or (System/getenv "SYSROOT") (.getAbsolutePath (io/file root ".cosmo-sysroot"))))
        net-dir (io/file root "vendor/net")
        cc (resolve-tool root "COSMOCC" "cosmocc")
        cxx (resolve-tool root "COSMOCXX" "cosmoc++")
        ar (resolve-tool root "COSMOAR" "cosmoar")
        bindir (.getParentFile (io/file cxx))
        force? (= "1" (System/getenv "FORCE"))
        nproc (str (.availableProcessors (Runtime/getRuntime)))]
    (.mkdirs (io/file sysroot "lib/.aarch64"))
    (.mkdirs (io/file sysroot "include"))
    (when-not (.isFile (io/file net-dir "mbedtls/include/mbedtls/ssl.h"))
      (fetch/fetch-net! root))
    (let [cfg (io/file sysroot "include/mbedtls_user_config.h")]
      (spit cfg "#pragma once\n#define MBEDTLS_THREADING_C\n#define MBEDTLS_THREADING_PTHREAD\n")
      (when (or force?
                (not (.isFile (io/file sysroot "lib/libmbedtls.a")))
                (not (.isFile (io/file sysroot "lib/.aarch64/libmbedtls.a"))))
        (println "==> mbedtls (MBEDTLS_THREADING_C)")
        (let [bdir (.getAbsolutePath (io/file root "target/mbedtls-build"))]
          (run-cmd! ["cmake" "-S" (.getAbsolutePath (io/file net-dir "mbedtls")) "-B" bdir
                     (str "-DCMAKE_C_COMPILER=" cc)
                     (str "-DCMAKE_AR=" ar) "-DCMAKE_RANLIB=/bin/true"
                     (str "-DCMAKE_C_COMPILER_AR=" ar) "-DCMAKE_C_COMPILER_RANLIB=/bin/true"
                     "-DCMAKE_BUILD_TYPE=Release"
                     "-DENABLE_TESTING=OFF" "-DENABLE_PROGRAMS=OFF" "-DUSE_SHARED_MBEDTLS_LIBRARY=OFF"
                     (str "-DCMAKE_C_FLAGS=-Os -ffunction-sections -fdata-sections -w -DMBEDTLS_USER_CONFIG_FILE='\"" (.getAbsolutePath cfg) "\"'")])
          (run-cmd! ["cmake" "--build" bdir (str "-j" nproc) "--target" "mbedtls" "mbedx509" "mbedcrypto"])
          (doseq [lib ["libmbedtls.a" "libmbedx509.a" "libmbedcrypto.a"]]
            (io/copy (io/file bdir "library" lib) (io/file sysroot "lib" lib))
            (io/copy (io/file bdir "library/.aarch64" lib) (io/file sysroot "lib/.aarch64" lib)))))
      (when (or force?
                (not (.isFile (io/file sysroot "lib/libada.a")))
                (not (.isFile (io/file sysroot "lib/.aarch64/libada.a"))))
        (println "==> ada-url")
        (let [obj (io/file root "target/ada-obj/ada.o")
              aobj (io/file root "target/ada-obj/.aarch64/ada.o")]
          (.mkdirs (.getParentFile aobj))
          (if (seq (System/getenv "SEQUENTIAL"))
            (do
              (run-cmd! [(.getAbsolutePath (io/file bindir "x86_64-unknown-cosmo-c++")) "-U__linux__"
                         "-std=gnu++20" "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                         "-c" (.getAbsolutePath (io/file net-dir "ada.cpp")) "-o" (.getAbsolutePath obj)])
              (run-cmd! [(.getAbsolutePath (io/file bindir "aarch64-unknown-cosmo-c++")) "-U__linux__"
                         "-std=gnu++20" "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                         "-c" (.getAbsolutePath (io/file net-dir "ada.cpp")) "-o" (.getAbsolutePath aobj)]))
            (run-cmd! [cxx "-std=gnu++20" "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                       "-c" (.getAbsolutePath (io/file net-dir "ada.cpp")) "-o" (.getAbsolutePath obj)]))
          (.delete (io/file sysroot "lib/libada.a"))
          (.delete (io/file sysroot "lib/.aarch64/libada.a"))
          (run-cmd! [ar "qc" (.getAbsolutePath (io/file sysroot "lib/libada.a")) (.getAbsolutePath obj)]))))))

(defn build-json! [^File root]
  (let [sysroot (io/file (or (System/getenv "SYSROOT") (.getAbsolutePath (io/file root ".cosmo-sysroot"))))
        json-dir (io/file root "vendor/json")
        cc (resolve-tool root "COSMOCC" "cosmocc")
        ar (resolve-tool root "COSMOAR" "cosmoar")
        bindir (.getParentFile (io/file cc))
        force? (= "1" (System/getenv "FORCE"))]
    (.mkdirs (io/file sysroot "lib/.aarch64"))
    (when-not (.isFile (io/file json-dir "yyjson.c"))
      (fetch/fetch-json! root))
    (when (or force?
              (not (.isFile (io/file sysroot "lib/libyyjson.a")))
              (not (.isFile (io/file sysroot "lib/.aarch64/libyyjson.a"))))
      (println "==> yyjson")
      (let [obj (io/file root "target/yyjson-obj/yyjson.o")
            aobj (io/file root "target/yyjson-obj/.aarch64/yyjson.o")]
        (.mkdirs (.getParentFile aobj))
        (if (seq (System/getenv "SEQUENTIAL"))
          (do
            (run-cmd! [(.getAbsolutePath (io/file bindir "x86_64-unknown-cosmo-cc")) "-U__linux__"
                       "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                       "-c" (.getAbsolutePath (io/file json-dir "yyjson.c")) "-o" (.getAbsolutePath obj)])
            (run-cmd! [(.getAbsolutePath (io/file bindir "aarch64-unknown-cosmo-cc")) "-U__linux__"
                       "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                       "-c" (.getAbsolutePath (io/file json-dir "yyjson.c")) "-o" (.getAbsolutePath aobj)]))
          (run-cmd! [cc "-Os" "-ffunction-sections" "-fdata-sections" "-w"
                     "-c" (.getAbsolutePath (io/file json-dir "yyjson.c")) "-o" (.getAbsolutePath obj)]))
        (.delete (io/file sysroot "lib/libyyjson.a"))
        (.delete (io/file sysroot "lib/.aarch64/libyyjson.a"))
        (run-cmd! [ar "qc" (.getAbsolutePath (io/file sysroot "lib/libyyjson.a")) (.getAbsolutePath obj)])))))

(defn build-all! [^File root]
  (build-base-sysroot! root)
  (build-net! root)
  (build-json! root))
