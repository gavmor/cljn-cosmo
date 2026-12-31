(ns leiningen.cosmo.build
  "Emit C++ via host jank and compile/link console or GUI Cosmopolitan APE binaries
  (replaces bin/build-app.sh, scripts/emit-cpp.sh, scripts/build-app.sh, scripts/build-gui.sh)."
  (:refer-clojure :exclude [run!])
  (:require [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [leiningen.cosmo.cache :as cache]
            [leiningen.cosmo.fetch :as fetch]
            [leiningen.cosmo.sysroot :as sysroot])
  (:import [java.io File]
           [java.util Arrays]))

(defn- resolve-tool [^File kit-root env-key default-name]
  (or (System/getenv env-key)
      (let [bundled (io/file kit-root ".toolchain/cosmocc/bin" default-name)]
        (when (.canExecute bundled) (.getAbsolutePath bundled)))
      (let [{:keys [exit out]} (sh/sh "which" default-name)]
        (when (zero? exit) (str/trim out)))
      (throw (ex-info (str "Required tool not found: " default-name) {}))))

(defn- run! [cmd & [env-map]]
  (let [args (if env-map (concat cmd [:env (merge (into {} (System/getenv)) env-map)]) cmd)
        {:keys [exit out err]} (apply sh/sh args)]
    (when-not (zero? exit)
      (throw (ex-info (str "Command failed (" exit "): " (str/join " " cmd) "\n" out err)
                      {:cmd cmd :exit exit})))
    out))

(defn- bytes-equal? [^File a ^File b]
  (and (.isFile a) (.isFile b)
       (= (.length a) (.length b))
       (Arrays/equals (java.nio.file.Files/readAllBytes (.toPath a))
                      (java.nio.file.Files/readAllBytes (.toPath b)))))

(defn- copy-if-changed! [^File src ^File dst]
  (.mkdirs (.getParentFile dst))
  (when-not (bytes-equal? src dst)
    (io/copy src dst)))

(defn- write-if-changed! [text ^File dst]
  (.mkdirs (.getParentFile dst))
  (let [tmp (File/createTempFile "cljn-" ".tmp" (.getParentFile dst))]
    (try
      (spit tmp text)
      (when-not (bytes-equal? tmp dst)
        (io/copy tmp dst))
      (finally
        (.delete tmp)))))

(defn- find-files [^File dir suffix]
  (if-not (.isDirectory dir)
    []
    (->> (file-seq dir)
         (filter #(and (.isFile ^File %) (str/ends-with? (.getName ^File %) suffix)))
         (sort-by #(.getAbsolutePath ^File %)))))

(defn load-fn-name [ns-str]
  (str "jank_load_" (str/replace (str ns-str) #"[.-]" "_")))

(defn write-modules-inc!
  "Generate modules.inc mapping namespace -> jank_load_* for ape_main.cpp / gui_main.cpp."
  [^File gen-dir]
  (let [gp (.toPath (.getCanonicalFile gen-dir))
        lines (for [^File cpp (find-files gen-dir ".cpp")
                    :let [rel (str (.relativize gp (.toPath (.getCanonicalFile cpp))))
                          ns-str (-> (subs rel 0 (- (count rel) 4))
                                     (str/replace "/" ".")
                                     (str/replace "_" "-"))]]
                (format "JANK_MODULE(\"%s\", %s)" ns-str (load-fn-name ns-str)))]
    (spit (io/file gen-dir "modules.inc") (str (str/join "\n" lines) "\n"))
    lines))

(defn emit-cpp!
  "Host-side codegen: lower clojure.core, clojure.string, and main-ns to C++."
  [{:keys [kit-root app-dir main-ns source-paths resource-dirs gen-dir jank-bin jank-src-dir]}]
  (let [kit (io/file kit-root)
        app (io/file (or app-dir kit))
        source-paths (or source-paths
                         (if (= (.getCanonicalPath app) (.getCanonicalPath kit))
                           ["examples"]
                           ["src"]))
        ;; Kit-root (prebuilt bundle) wins over mise env, which
        ;; points at the kit checkout that has no host jank.
        jank (let [bundled (io/file kit ".toolchain/host-jank/usr/local/bin/jank")]
               (io/file (or jank-bin
                            (when (.canExecute bundled) bundled)
                            (System/getenv "JANK_BIN")
                            bundled)))
        jank-src (let [bundled (io/file kit "vendor/clojurenative")]
                   (io/file (or jank-src-dir
                                (when (.isDirectory bundled) bundled)
                                (System/getenv "JANK_SRC_DIR")
                                bundled)))
        gen (io/file (or gen-dir (io/file app "target/gen-cpp")))
        gen-raw (io/file app "target/gen-raw")
        core-src (io/file app "target/core-src")
        tmpdir (io/file (or (System/getenv "TMPDIR") (io/file app "target/tmp")))]
    (when-not (.canExecute jank)
      (throw (ex-info (str "Host jank not found at " (.getAbsolutePath jank)) {})))
    (.mkdirs tmpdir)
    (cache/delete-recursively! gen-raw)
    (cache/delete-recursively! core-src)
    (.mkdirs (io/file gen "clojure"))
    (.mkdirs (io/file core-src "clojure"))
    (let [res-env (when (seq resource-dirs)
                    (str/join ":" (map #(.getAbsolutePath ^File %) resource-dirs)))
          env (cond-> {"TMPDIR" (.getAbsolutePath tmpdir)}
                res-env (assoc "KIT_RESOURCE_DIR" res-env))]
      ;; 1. clojure.core via core2 rename
      (io/copy (io/file jank-src "compiler+runtime/src/jank/clojure/core.jank")
               (io/file core-src "clojure/core2.jank"))
      (println "==> compile-module clojure.core2 -> cpp")
      (run! [(.getAbsolutePath jank) "--module-path" (.getAbsolutePath core-src)
             "--target-dir" (.getAbsolutePath gen-raw) "--output-target" "cpp"
             "compile-module" "clojure.core2"] env)
      (let [^File c2 (first (filter #(= "core2.cpp" (.getName ^File %)) (find-files gen-raw ".cpp")))]
        (when-not c2 (throw (ex-info "core2.cpp was not emitted" {})))
        (write-if-changed! (str/replace (slurp c2) "core2" "core") (io/file gen "clojure/core.cpp")))

      ;; 1b. clojure.string via string2 rename
      (spit (io/file core-src "clojure/string2.jank")
            (str/replace (slurp (io/file jank-src "compiler+runtime/src/jank/clojure/string.jank"))
                         "(ns clojure.string" "(ns clojure.string2"))
      (println "==> compile-module clojure.string2 -> cpp")
      (run! [(.getAbsolutePath jank) "--module-path" (.getAbsolutePath core-src)
             "--target-dir" (.getAbsolutePath gen-raw) "--output-target" "cpp"
             "compile-module" "clojure.string2"] env)
      (let [^File s2 (first (filter #(= "string2.cpp" (.getName ^File %)) (find-files gen-raw ".cpp")))]
        (when-not s2 (throw (ex-info "string2.cpp was not emitted" {})))
        (write-if-changed! (str/replace (slurp s2) "string2" "string") (io/file gen "clojure/string.cpp")))

      ;; 2. Application module and its dependencies
      (println "==> compile-module" main-ns "-> cpp")
      (let [kit-src-dir (let [s (io/file kit "src")] (if (.isDirectory s) s (io/file kit "lib")))
            mod-path (str/join ":" (conj (mapv #(.getAbsolutePath (io/file app %)) source-paths)
                                         (.getAbsolutePath kit-src-dir)))]
        (run! [(.getAbsolutePath jank) "--module-path" mod-path
               "-I" (.getAbsolutePath (io/file kit "cpp"))
               "--target-dir" (.getAbsolutePath gen-raw) "--output-target" "cpp"
               "compile-module" (str main-ns)] env))

      (let [emitted (atom #{"clojure/core.cpp" "clojure/string.cpp"})]
        (doseq [^File cpp (find-files gen-raw ".cpp")]
          (let [p (.getAbsolutePath cpp)
                idx (.indexOf p "/_cache/")]
            (when (>= idx 0)
              (let [after (subs p (+ idx 8))
                    slash (.indexOf after "/")
                    rel (when (>= slash 0) (subs after (inc slash)))]
                (when (and rel (not (#{"clojure/core2.cpp" "clojure/string2.cpp"} rel)))
                  (swap! emitted conj rel)
                  (copy-if-changed! cpp (io/file gen rel)))))))
        (let [gp (.toPath (.getCanonicalFile gen))]
          (doseq [^File old (find-files gen ".cpp")
                  :let [rel (str (.relativize gp (.toPath (.getCanonicalFile old))))]
                  :when (not (contains? @emitted rel))]
            (.delete old))))
      (write-modules-inc! gen)
      gen)))

(defn- has-cap? [caps cap-str]
  (let [short-name (last (str/split cap-str #"/"))]
    (boolean (some #(or (= % cap-str) (= % short-name)) caps))))

(defn- palanteer-enabled? [caps]
  (or (has-cap? caps "diag/palanteer")
      (let [v (System/getenv "KIT_PALANTEER")]
        (and v (not (str/blank? v)) (not= "0" (str/trim v))))))

(defn- arch-mode []
  (let [a (some-> (System/getenv "KIT_ARCH") str/trim str/lower-case)]
    (case a
      ("x86_64" "amd64") :x86_64
      ("aarch64" "arm64") :aarch64
      :fat)))

(defn- parse-opt-flags [env-val default-flags]
  (if (and env-val (not (str/blank? env-val)))
    (vec (str/split (str/trim env-val) #"\s+"))
    default-flags))

(defn- app-opt-flags []
  (parse-opt-flags (System/getenv "JANK_APP_OPT") ["-Os" "-fno-inline"]))

(defn- ui-opt-flags []
  (parse-opt-flags (System/getenv "KIT_UI_OPT") ["-Oz"]))

(defn- fresh-obj? [^File build-dir ^File src ^File obj extra-deps]
  (let [mode (arch-mode)
        aarch (io/file build-dir ".aarch64" (.getName obj))
        target-file (if (= mode :aarch64) aarch obj)
        files-ok? (case mode
                    :x86_64 (.isFile obj)
                    :aarch64 (.isFile aarch)
                    (and (.isFile obj) (.isFile aarch)))]
    (and files-ok?
         (> (.lastModified target-file) (.lastModified src))
         (every? #(or (not (.isFile ^File %)) (> (.lastModified target-file) (.lastModified ^File %)))
                 extra-deps))))

(defn- compile-tu!
  ([cc-or-cxx is-c? ^File build-dir opt ^File src ^File obj flags extra-deps]
   (compile-tu! cc-or-cxx is-c? build-dir opt src obj flags extra-deps true))
  ([cc-or-cxx is-c? ^File build-dir opt ^File src ^File obj flags extra-deps rtti-exc?]
   (if (fresh-obj? build-dir src obj extra-deps)
     (println "  cached" (.getName src))
     (do
       (println " " (.getName src))
       (let [opt-vec (if (string? opt) (parse-opt-flags opt []) (vec opt))
             base (if is-c?
                    (into opt-vec ["-ffunction-sections" "-fdata-sections" "-mcosmo" "-w"])
                    (into (into ["-std=gnu++20"] opt-vec)
                          (concat ["-ffunction-sections" "-fdata-sections" "-w"]
                                  (if rtti-exc? ["-frtti" "-fexceptions"] ["-fno-rtti" "-fno-exceptions"]))))
             mode (arch-mode)
             bindir (.getParentFile (io/file cc-or-cxx))
             aarch-obj (io/file build-dir ".aarch64" (.getName obj))
             x86-tool (.getAbsolutePath (io/file bindir (str "x86_64-unknown-cosmo-" (if is-c? "cc" "c++"))))
             arm-tool (.getAbsolutePath (io/file bindir (str "aarch64-unknown-cosmo-" (if is-c? "cc" "c++"))))]
         (case mode
           :x86_64
           (run! (concat [x86-tool "-U__linux__"] base flags ["-c" (.getAbsolutePath src) "-o" (.getAbsolutePath obj)]))

           :aarch64
           (do
             (.mkdirs (.getParentFile aarch-obj))
             (run! (concat [arm-tool "-U__linux__"] base flags ["-c" (.getAbsolutePath src) "-o" (.getAbsolutePath aarch-obj)])))

           ;; :fat (default)
           (if (seq (System/getenv "SEQUENTIAL"))
             (do
               (.mkdirs (.getParentFile aarch-obj))
               (run! (concat [x86-tool "-U__linux__"] base flags ["-c" (.getAbsolutePath src) "-o" (.getAbsolutePath obj)]))
               (run! (concat [arm-tool "-U__linux__"] base flags ["-c" (.getAbsolutePath src) "-o" (.getAbsolutePath aarch-obj)])))
             (run! (concat [cc-or-cxx] base flags ["-c" (.getAbsolutePath src) "-o" (.getAbsolutePath obj)])))))))))

(defn- jank-include-flags [^File kit ^File cr]
  (conj (mapv #(str "-I" (.getAbsolutePath (io/file cr %))) sysroot/jank-includes)
        (str "-I" (.getAbsolutePath (io/file kit "cpp/stubs")))))

(def ^:private app-jank-defs
  ["-DGC_THREADS" "-DPOINTER_MASK=0x0000FFFFFFFFFFFF"
   "-DIMMER_HAS_LIBGC=1" "-DIMMER_TAGGED_NODE=0" "-DHAVE_CXX14=1"
   "-DFOLLY_HAVE_JEMALLOC=0" "-DFOLLY_HAVE_TCMALLOC=0"
   "-DFOLLY_ASSUME_NO_JEMALLOC=1" "-DFOLLY_ASSUME_NO_TCMALLOC=1"
   "-DCPPTRACE_STATIC_DEFINE" "-DJANK_CLANG_MAJOR_VERSION=\"23\"" "-DNDEBUG"])

(defn- zip-resources! [^File out-bin resource-dirs]
  (doseq [^File rdir resource-dirs
          :when (and rdir (.isDirectory rdir) (seq (find-files rdir "")))]
    (let [{:keys [exit out err]}
          (sh/sh "zip" "-9" "-q" "-r" (.getAbsolutePath out-bin) "." :dir (.getAbsolutePath rdir))]
      (when-not (zero? exit)
        (throw (ex-info (str "zip resources failed (" exit "): " out err)
                        {:dir (.getAbsolutePath rdir) :exit exit}))))))

(defn- link-ape! [cxx ^File sysroot ^File out-bin objs net-libs link-extra caps ^File kit resource-dirs]
  (.mkdirs (.getParentFile out-bin))
  (let [mode (arch-mode)
        bindir (.getParentFile (io/file cxx))
        link-cxx (case mode
                   :x86_64 (.getAbsolutePath (io/file bindir "x86_64-unknown-cosmo-c++"))
                   :aarch64 (.getAbsolutePath (io/file bindir "aarch64-unknown-cosmo-c++"))
                   cxx)
        lib-dir (if (= mode :aarch64)
                  (io/file sysroot "lib/.aarch64")
                  (io/file sysroot "lib"))
        link-objs (if (= mode :aarch64)
                    (map #(io/file (.getParentFile ^File %) ".aarch64" (.getName ^File %)) objs)
                    objs)
        link-net-libs (if (= mode :aarch64)
                        (map #(.getAbsolutePath (io/file lib-dir (.getName (io/file %)))) net-libs)
                        net-libs)
        keep-sym? (seq (System/getenv "KIT_KEEP_SYMBOLS"))
        gc-flags (if (some #(= % "-Wl,--gc-sections") link-extra)
                   link-extra
                   (conj (vec link-extra) "-Wl,--gc-sections"))
        cmd (concat [link-cxx]
                    (map #(.getAbsolutePath ^File %) link-objs)
                    [(if keep-sym? "-g" "-s")]
                    gc-flags
                    ["-Wl,--wrap=fflush" "-Wl,--wrap=fclose"
                     "-Wl,--whole-archive" (.getAbsolutePath (io/file lib-dir "libjank-static-runtime.a"))
                     "-Wl,--no-whole-archive"]
                    link-net-libs
                    [(.getAbsolutePath (io/file lib-dir "libcpptrace.a"))
                     (.getAbsolutePath (io/file lib-dir "libgctba.a"))
                     (.getAbsolutePath (io/file lib-dir "libgc.a"))
                     "-lpthread" "-lm" "-o" (.getAbsolutePath out-bin)])]
    (run! cmd)
    (when (has-cap? caps "net/http")
      (let [ca (io/file kit "vendor/net/cacert.pem")]
        (when-not (and (.isFile ca) (pos? (.length ca)))
          (fetch/fetch-net! kit))
        (run! ["zip" "-9" "-qj" (.getAbsolutePath out-bin) (.getAbsolutePath ca)])))
    (zip-resources! out-bin resource-dirs)
    (println (format "Built APE binary (%s): %s (%d KiB)" (name mode) (.getAbsolutePath out-bin) (quot (.length out-bin) 1024)))))

(defn- compile-palanteer-bridge! [cxx ^File kit ^File cr ^File bdir opt]
  (when-not (.isFile (io/file kit "vendor/palanteer/palanteer.h"))
    (fetch/fetch-palanteer! kit))
  (let [pobj (io/file bdir "palanteer_bridge.o")]
    (compile-tu! cxx false bdir opt (io/file kit "cpp/palanteer_bridge.cpp") pobj
                 ["-DKIT_PALANTEER" "-DKIT_PALANTEER_HAS_GC"
                  (str "-I" (.getAbsolutePath (io/file kit "cpp")))
                  (str "-I" (.getAbsolutePath (io/file kit "vendor/palanteer")))
                  (str "-I" (.getAbsolutePath (io/file cr "third-party/bdwgc/include")))]
                 [(io/file kit "cpp/palanteer_bridge.hpp")
                  (io/file kit "vendor/palanteer/palanteer.h")])
    pobj))

(defn build-console!
  [{:keys [kit-root sysroot gen-dir build-dir out-bin entry-ns capabilities resource-dirs]
    :or {entry-ns "portable-app.core" capabilities [] resource-dirs []}}]
  (let [kit (io/file kit-root)
        sr (io/file (or sysroot (io/file kit ".cosmo-sysroot")))
        cr (io/file kit "vendor/clojurenative/compiler+runtime")
        gen (io/file gen-dir)
        bdir (io/file build-dir)
        out (io/file out-bin)
        cxx (resolve-tool kit "COSMOCXX" "cosmoc++")
        opt (app-opt-flags)
        load-fn (load-fn-name entry-ns)
        pl? (palanteer-enabled? capabilities)
        pl-suffix (if pl? "_pl" "")
        includes (into (jank-include-flags kit cr)
                       [(str "-I" (.getAbsolutePath gen))
                        (str "-I" (.getAbsolutePath (io/file kit "cpp")))])
        defs (cond-> (into app-jank-defs
                           [(str "-DJANK_ENTRY_NS=\"" entry-ns "\"")
                            (str "-DJANK_ENTRY_LOAD_FN=" load-fn)])
               (has-cap? capabilities "net/http") (conj "-DKIT_NET_HTTP")
               (has-cap? capabilities "data/json") (conj "-DKIT_DATA_JSON")
               (has-cap? capabilities "media/image") (conj "-DKIT_MEDIA_IMAGE")
               pl? (conj "-DKIT_PALANTEER"))
        flags (into ["-include" (.getAbsolutePath (io/file kit "cpp/cosmo_shim.hpp"))]
                    (concat defs includes))
        net-libs (cond-> []
                   (has-cap? capabilities "net/http")
                   (into (map #(.getAbsolutePath (io/file sr "lib" %))
                              ["libada.a" "libmbedtls.a" "libmbedx509.a" "libmbedcrypto.a"]))
                   (has-cap? capabilities "data/json")
                   (conj (.getAbsolutePath (io/file sr "lib/libyyjson.a"))))
        link-extra ["-Wl,--gc-sections"]
        objs (atom [])]
    (.mkdirs (io/file bdir ".aarch64"))
    (let [ape-obj (io/file bdir (str "ape_main_" load-fn pl-suffix ".o"))
          om-obj (io/file bdir "open_memstream.o")
          fs-obj (io/file bdir "fs_bridge.o")]
      (compile-tu! cxx false bdir opt (io/file kit "cpp/ape_main.cpp") ape-obj flags
                   [(io/file gen "modules.inc") (io/file kit "cpp/palanteer_bridge.hpp")])
      (compile-tu! cxx false bdir opt (io/file kit "cpp/open_memstream.cpp") om-obj flags [])
      (compile-tu! cxx false bdir (ui-opt-flags) (io/file kit "cpp/fs_bridge.cpp") fs-obj flags [] false)
      (swap! objs into [ape-obj om-obj fs-obj]))
    (when pl?
      (swap! objs conj (compile-palanteer-bridge! cxx kit cr bdir opt)))
    (when (has-cap? capabilities "net/http")
      (let [nobj (io/file bdir "net_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/net_bridge.cpp") nobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/net")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/net/mbedtls/include")))
                      (str "-I" (.getAbsolutePath (io/file cr "third-party/zip/src")))
                      (str "-DMBEDTLS_USER_CONFIG_FILE=\"" (.getAbsolutePath (io/file sr "include/mbedtls_user_config.h")) "\"")]
                     [])
        (swap! objs conj nobj)))
    (when (has-cap? capabilities "data/json")
      (let [jobj (io/file bdir "json_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/json_bridge.cpp") jobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/json")))]
                     [])
        (swap! objs conj jobj)))
    (when (has-cap? capabilities "media/image")
      (when-not (.isFile (io/file kit "vendor/image/stb_image.h"))
        (fetch/fetch-image! kit))
      (let [iobj (io/file bdir "image_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/image_bridge.cpp") iobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/image")))
                      (str "-I" (.getAbsolutePath (io/file cr "third-party/zip/src")))]
                     [(io/file kit "cpp/png_stream.hpp")])
        (swap! objs conj iobj)))
    (let [gp (.toPath (.getCanonicalFile gen))]
      (doseq [^File src (find-files gen ".cpp")
              :let [rel (str (.relativize gp (.toPath (.getCanonicalFile src))))
                    obj (io/file bdir (str (str/replace rel "/" "_") pl-suffix ".o"))]]
        (compile-tu! cxx false bdir opt src obj flags [(io/file kit "cpp/palanteer_bridge.hpp")])
        (swap! objs conj obj)))
    (link-ape! cxx sr out @objs net-libs link-extra capabilities kit resource-dirs)))

(defn build-gui!
  [{:keys [kit-root sysroot gen-dir build-dir out-bin entry-ns capabilities resource-dirs]
    :or {entry-ns "app.core" capabilities ["ui/core" "ui/plots" "ui/nodes"] resource-dirs []}}]
  (let [kit (io/file kit-root)
        sr (io/file (or sysroot (io/file kit ".cosmo-sysroot")))
        cr (io/file kit "vendor/clojurenative/compiler+runtime")
        gui (io/file kit "vendor/gui")
        cs (io/file gui "cosmo-sokol")
        gen (io/file gen-dir)
        bdir (io/file build-dir)
        out (io/file out-bin)
        cc (resolve-tool kit "COSMOCC" "cosmocc")
        cxx (resolve-tool kit "COSMOCXX" "cosmoc++")
        cosmo-home (.getParentFile (.getParentFile (io/file cc)))
        opt (app-opt-flags)
        ui-opt (ui-opt-flags)
        load-fn (load-fn-name entry-ns)
        td? (has-cap? capabilities "ui/test-driver")
        te? (has-cap? capabilities "ui/imgui-test-engine")
        _ (when (and td? te?)
            (throw (ex-info "Capabilities :ui/test-driver and :ui/imgui-test-engine are mutually exclusive (both implement IMGUI_ENABLE_TEST_ENGINE hooks)."
                            {:code :kit/conflicting-capabilities})))
        imgui-te? (or td? te?)
        td-suffix (cond td? "_td" te? "_te" :else "")
        te-defs (if te?
                  ["-DKIT_UI_IMGUI_TEST_ENGINE"
                   "-DIMGUI_ENABLE_TEST_ENGINE"
                   "-DIMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL=1"
                   "-DIMGUI_TEST_ENGINE_ENABLE_CAPTURE=1"
                   "-DIMGUI_STB_NAMESPACE=ImGuiTeStb"]
                  [])
        pl? (palanteer-enabled? capabilities)
        pl-suffix (if pl? "_pl" "")
        cap-defs (cond-> []
                   (has-cap? capabilities "ui/plots") (conj "-DKIT_UI_PLOTS")
                   (has-cap? capabilities "ui/nodes") (conj "-DKIT_UI_NODES")
                   td? (into ["-DKIT_UI_TEST_DRIVER" "-DIMGUI_ENABLE_TEST_ENGINE"])
                   te? (into te-defs)
                   (has-cap? capabilities "ui/file-dialog") (conj "-DKIT_UI_FILE_DIALOG")
                   (has-cap? capabilities "ui/imwindow") (conj "-DKIT_UI_IMWINDOW")
                   (has-cap? capabilities "net/http") (conj "-DKIT_NET_HTTP")
                   (has-cap? capabilities "data/json") (conj "-DKIT_DATA_JSON")
                   (has-cap? capabilities "media/image") (conj "-DKIT_MEDIA_IMAGE")
                   pl? (conj "-DKIT_PALANTEER"))
        imgui-test-defs (if imgui-te? ["-DIMGUI_ENABLE_TEST_ENGINE"] [])
        implot-type-defs (if (seq (System/getenv "KIT_IMPLOT_ALL_TYPES"))
                           []
                           ["-DIMPLOT_CUSTOM_NUMERIC_TYPES=(double)"])
        gui-includes (cond-> (conj (mapv #(str "-I" (.getAbsolutePath (io/file gui %)))
                                         ["sokol" "imgui" "implot" "imnodes" "imsearch" "imgui-knobs" "imgui-toggle" "imgui-file-dialog"])
                                   (str "-I" (.getAbsolutePath (io/file kit "cpp")))
                                   (str "-I" (.getAbsolutePath gen)))
                       te? (conj (str "-I" (.getAbsolutePath (io/file gui "imgui-test-engine")))
                                 (str "-I" (.getAbsolutePath (io/file gui "imgui-test-engine/imgui_test_engine")))))
        jank-includes (jank-include-flags kit cr)
        sokol-flags [(str "-I" (.getAbsolutePath (io/file gui "sokol")))
                     (str "-I" (.getAbsolutePath (io/file gui "imgui")))]
        nt-inc (str "-I" (.getAbsolutePath (io/file cosmo-home "include/libc/nt")))
        net-libs (cond-> []
                   (has-cap? capabilities "net/http")
                   (into (map #(.getAbsolutePath (io/file sr "lib" %))
                              ["libada.a" "libmbedtls.a" "libmbedx509.a" "libmbedcrypto.a"]))
                   (has-cap? capabilities "data/json")
                   (conj (.getAbsolutePath (io/file sr "lib/libyyjson.a"))))
        link-extra ["-Wl,--gc-sections"]
        objs (atom [])
        add-obj! (fn [o] (swap! objs conj o))]
    (.mkdirs (io/file bdir ".aarch64"))
    ;; cosmo-sokol platform C shims (compiled at -Oz)
    (doseq [[rel obj-name extra]
            [["shims/sokol/sokol_windows.c" "sokol_windows.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/win32"))) nt-inc "-std=gnu23"]]
             ["shims/sokol/sokol_linux.c" "sokol_linux.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/linux")))]]
             ["shims/sokol/sokol_macos.c" "sokol_macos.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/macos"))) (str "-I" (.getAbsolutePath (io/file cs "shims/linux")))]]
             ["shims/sokol/sokol_macos_gfx.c" "sokol_macos_gfx.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/macos"))) (str "-I" (.getAbsolutePath (io/file cs "shims/linux")))]]
             ["shims/macos/objc_runtime.c" "objc_runtime.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/macos")))]]
             ["shims/sokol/sokol_shared.c" "sokol_shared.o" []]
             ["shims/sokol/sokol_cosmo.c" "sokol_cosmo.o" []]
             ["shims/linux/gl.c" "gl.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/linux")))]]
             ["shims/linux/x11.c" "x11.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/linux")))]]
             ["nvapi/nvapi.c" "nvapi.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/win32"))) nt-inc "-std=gnu23"]]
             ["win32_tweaks.c" "win32_tweaks.o" [(str "-I" (.getAbsolutePath (io/file cs "shims/win32"))) nt-inc "-std=gnu23"]]]]
      (let [obj (io/file bdir obj-name)]
        (compile-tu! cc true bdir ui-opt (io/file cs rel) obj (into sokol-flags extra) [])
        (add-obj! obj)))
    ;; Upstream Dear ImGui + ImPlot (double-only by default) + widgets at -Oz -fno-rtti -fno-exceptions
    (let [gui-srcs (cond-> ["imgui/imgui.cpp" "imgui/imgui_draw.cpp" "imgui/imgui_tables.cpp" "imgui/imgui_widgets.cpp"
                            "imsearch/imsearch.cpp" "imgui-knobs/imgui-knobs.cpp"
                            "imgui-toggle/imgui_toggle.cpp" "imgui-toggle/imgui_toggle_palette.cpp"
                            "imgui-toggle/imgui_toggle_presets.cpp" "imgui-toggle/imgui_toggle_renderer.cpp"]
                     (has-cap? capabilities "ui/plots") (into ["implot/implot.cpp" "implot/implot_items.cpp"])
                     (has-cap? capabilities "ui/nodes") (conj "imnodes/imnodes.cpp"))]
      (doseq [rel gui-srcs
              :let [src (io/file gui rel)
                    base (str/replace (.getName src) #"\.cpp$" "")
                    obj (io/file bdir (str base td-suffix ".o"))
                    extra (if (= rel "implot/implot_items.cpp")
                            (concat gui-includes imgui-test-defs implot-type-defs)
                            (concat gui-includes imgui-test-defs))]]
        (compile-tu! cxx false bdir ui-opt src obj extra [] false)
        (add-obj! obj)))
    ;; Opt-in Dear ImGui Test Engine (ocornut/imgui_test_engine v1.91.5)
    (when te?
      (when-not (.isFile (io/file gui "imgui-test-engine/imgui_test_engine/imgui_te_engine.cpp"))
        (fetch/fetch-test-engine! kit))
      (let [te-srcs ["imgui-test-engine/imgui_test_engine/imgui_capture_tool.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_context.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_coroutine.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_engine.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_exporters.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_perftool.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_ui.cpp"
                     "imgui-test-engine/imgui_test_engine/imgui_te_utils.cpp"]]
        (doseq [rel te-srcs
                :let [src (io/file gui rel)
                      base (str/replace (.getName src) #"\.cpp$" "")
                      obj (io/file bdir (str base ".o"))]]
          (compile-tu! cxx false bdir ui-opt src obj (into gui-includes te-defs) [] false)
          (add-obj! obj))))
    ;; Bridge + GUI main + shims
    (let [cap-slug (str/replace (str/join "_" capabilities) #"[,/]" "_")
          pb-obj (io/file bdir (str "plot_bridge_" cap-slug pl-suffix ".o"))
          gm-obj (io/file bdir (str "gui_main_" load-fn "_" cap-slug td-suffix pl-suffix ".o"))
          om-obj (io/file bdir "open_memstream.o")
          fs-obj (io/file bdir "fs_bridge.o")]
      (compile-tu! cxx false bdir ui-opt (io/file kit "cpp/plot_bridge.cpp") pb-obj
                   (into gui-includes cap-defs)
                   [(io/file kit "cpp/plot_bridge.hpp") (io/file kit "cpp/kit_test_driver.hpp")
                    (io/file kit "cpp/imgui_te_bridge.hpp") (io/file kit "cpp/window_activity.hpp")
                    (io/file kit "cpp/palanteer_bridge.hpp")]
                   false)
      (add-obj! pb-obj)
      (when td?
        (let [td-obj (io/file bdir "kit_test_driver.o")]
          (compile-tu! cxx false bdir ui-opt (io/file kit "cpp/kit_test_driver.cpp") td-obj
                       (conj (into gui-includes cap-defs)
                             (str "-I" (.getAbsolutePath (io/file cr "third-party/zip/src"))))
                       [(io/file kit "cpp/kit_test_driver.hpp") (io/file kit "cpp/plot_bridge.hpp")
                        (io/file kit "cpp/window_activity.hpp")])
          (add-obj! td-obj)))
      (when te?
        (let [te-obj (io/file bdir "imgui_te_bridge.o")]
          (compile-tu! cxx false bdir ui-opt (io/file kit "cpp/imgui_te_bridge.cpp") te-obj
                       (into gui-includes cap-defs)
                       [(io/file kit "cpp/imgui_te_bridge.hpp") (io/file kit "cpp/window_activity.hpp")]
                       false)
          (add-obj! te-obj)))
      (compile-tu! cxx false bdir opt (io/file kit "cpp/gui_main.cpp") gm-obj
                   (concat gui-includes jank-includes app-jank-defs cap-defs
                           [(str "-DJANK_GUI_ENTRY_NS=\"" entry-ns "\"")
                            (str "-DJANK_GUI_ENTRY_LOAD_FN=" load-fn)
                            "-include" (.getAbsolutePath (io/file kit "cpp/cosmo_shim.hpp"))])
                   [(io/file kit "cpp/plot_bridge.hpp") (io/file kit "cpp/kit_test_driver.hpp")
                    (io/file kit "cpp/imgui_te_bridge.hpp") (io/file kit "cpp/gui_bridge.hpp")
                    (io/file kit "cpp/window_activity.hpp") (io/file kit "cpp/palanteer_bridge.hpp")
                    (io/file kit "cpp/imwindow_bridge.hpp")
                    (io/file gen "modules.inc")])
      (add-obj! gm-obj)
      (when pl?
        (add-obj! (compile-palanteer-bridge! cxx kit cr bdir opt)))
      (compile-tu! cxx false bdir opt (io/file kit "cpp/open_memstream.cpp") om-obj
                   (concat jank-includes app-jank-defs ["-include" (.getAbsolutePath (io/file kit "cpp/cosmo_shim.hpp"))]) [])
      (add-obj! om-obj)
      (compile-tu! cxx false bdir ui-opt (io/file kit "cpp/fs_bridge.cpp") fs-obj gui-includes [] false)
      (add-obj! fs-obj))
    (when (has-cap? capabilities "net/http")
      (let [nobj (io/file bdir "net_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/net_bridge.cpp") nobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/net")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/net/mbedtls/include")))
                      (str "-I" (.getAbsolutePath (io/file cr "third-party/zip/src")))
                      (str "-DMBEDTLS_USER_CONFIG_FILE=\"" (.getAbsolutePath (io/file sr "include/mbedtls_user_config.h")) "\"")]
                     [])
        (add-obj! nobj)))
    (when (has-cap? capabilities "data/json")
      (let [jobj (io/file bdir "json_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/json_bridge.cpp") jobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/json")))]
                     [])
        (add-obj! jobj)))
    (when (has-cap? capabilities "media/image")
      (when-not (.isFile (io/file kit "vendor/image/stb_image.h"))
        (fetch/fetch-image! kit))
      (let [iobj (io/file bdir "image_bridge.o")]
        (compile-tu! cxx false bdir "-Os" (io/file kit "cpp/image_bridge.cpp") iobj
                     [(str "-I" (.getAbsolutePath (io/file kit "cpp")))
                      (str "-I" (.getAbsolutePath (io/file kit "vendor/image")))
                      (str "-I" (.getAbsolutePath (io/file cr "third-party/zip/src")))]
                     [(io/file kit "cpp/png_stream.hpp")])
        (add-obj! iobj)))
    (when (has-cap? capabilities "ui/file-dialog")
      (when-not (.isFile (io/file gui "imgui-file-dialog/ImGuiFileDialog.cpp"))
        (fetch/fetch-gui! kit))
      (let [fd-obj (io/file bdir (str "imgui_file_dialog" td-suffix ".o"))
            fb-obj (io/file bdir (str "file_dialog_bridge" td-suffix ".o"))]
        ;; ImGuiFileDialog needs exceptions (regex filter catch) and a
        ;; platform macro for its POSIX dirent backend: cosmo libc++
        ;; __config #undefs __linux__ (verified 0.5.2 CI failure), and
        ;; __FreeBSD__/__APPLE__ break libc++ locale headers, so use
        ;; __OpenBSD__ -- IGFD's unix branch, libc++-tolerated, both arches.
        (compile-tu! cxx false bdir ui-opt
                     (io/file gui "imgui-file-dialog/ImGuiFileDialog.cpp") fd-obj
                     (conj (into gui-includes imgui-test-defs) "-D__OpenBSD__=1")
                     [] true)
        (add-obj! fd-obj)
        (compile-tu! cxx false bdir ui-opt
                     (io/file kit "cpp/file_dialog_bridge.cpp") fb-obj
                     (into gui-includes imgui-test-defs)
                     [(io/file kit "cpp/file_dialog_bridge.hpp")] false)
        (add-obj! fb-obj)))
    (when (has-cap? capabilities "ui/imwindow")
      (when-not (.isFile (io/file gui "imwindow/ImWindow/ImwWindowManager.cpp"))
        (fetch/fetch-gui! kit))
      (let [imw-root (io/file gui "imwindow")
            imw-dir (io/file imw-root "ImWindow")
            imw-includes (into (into gui-includes imgui-test-defs)
                               [(str "-I" (.getAbsolutePath imw-root))
                                (str "-I" (.getAbsolutePath imw-dir))])
            imw-srcs ["ImwContainer.cpp" "ImwMenu.cpp" "ImwPlatformWindow.cpp"
                      "ImwStatusBar.cpp" "ImwToolBar.cpp" "ImwWindow.cpp"
                      "ImwWindowManager.cpp"]
            ib-obj (io/file bdir (str "imwindow_bridge" td-suffix ".o"))]
        (doseq [f imw-srcs
                :let [src (io/file imw-dir f)
                      base (str/replace f #"\.cpp$" "")
                      obj (io/file bdir (str base td-suffix ".o"))]]
          (compile-tu! cxx false bdir ui-opt src obj imw-includes [] false)
          (add-obj! obj))
        (compile-tu! cxx false bdir ui-opt
                     (io/file kit "cpp/imwindow_bridge.cpp") ib-obj
                     imw-includes
                     [(io/file kit "cpp/imwindow_bridge.hpp")] false)
        (add-obj! ib-obj)))
    ;; Generated jank C++
    (let [gp (.toPath (.getCanonicalFile gen))
          gen-flags (concat gui-includes jank-includes app-jank-defs
                            (if pl? ["-DKIT_PALANTEER"] [])
                            ["-include" (.getAbsolutePath (io/file kit "cpp/cosmo_shim.hpp"))])]
      (doseq [^File src (find-files gen ".cpp")
              :let [rel (str (.relativize gp (.toPath (.getCanonicalFile src))))
                    obj (io/file bdir (str "gen_" (str/replace rel "/" "_") pl-suffix ".o"))]]
        (compile-tu! cxx false bdir opt src obj gen-flags [(io/file kit "cpp/palanteer_bridge.hpp")])
        (add-obj! obj)))
    (link-ape! cxx sr out @objs net-libs link-extra capabilities kit resource-dirs)))

(defn- cap-token [c]
  (if (keyword? c)
    (if (namespace c) (str (namespace c) "/" (name c)) (name c))
    (str c)))

(defn build-app!
  "Build every binary declared in manifest (from project.clj :cosmo or app.edn)
  using kit-root."
  [{:keys [kit-root app-dir manifest prebuilt?]}]
  (let [kit (io/file kit-root)
        app (io/file app-dir)
        jank (io/file kit ".toolchain/host-jank/usr/local/bin/jank")
        sr (io/file kit ".cosmo-sysroot")]
    (when (and prebuilt?
               (or (not (.canExecute jank))
                   (not (.isFile (io/file sr "lib/libjank-static-runtime.a")))))
      (throw (ex-info (str "Prebuilt kit incomplete at " (.getAbsolutePath kit)
                           " (missing host jank or sysroot); re-install kit or pass --source-build")
                      {:code :kit/incomplete-prebuilt})))
    (let [source-paths (or (:source-paths manifest) ["src"])
          resource-dirs (->> (or (:resource-paths manifest) ["resources"])
                             (map #(io/file app %))
                             (filter #(.isDirectory ^File %))
                             vec)]
      (doseq [b (:binaries manifest)]
        (let [bname (:name b)
              kind (:kind b)
              entry (str (:entry b))
              caps (mapv cap-token (or (:capabilities b)
                                       (if (= kind :gui) #{:ui/core} #{})))
              gen-dir (io/file app (str "target/gen-" bname))
              build-dir (io/file app (str "target/obj-" bname))
              out-bin (io/file app (str "target/" bname ".com"))]
          (println (format "==> %s (%s, entry %s, capabilities %s)"
                           bname (name kind) entry (if (seq caps) (str/join "," caps) "none")))
          (emit-cpp! {:kit-root kit :app-dir app :main-ns entry
                      :source-paths source-paths :resource-dirs resource-dirs
                      :gen-dir gen-dir})
          (if (= kind :gui)
            (build-gui! {:kit-root kit :sysroot sr :gen-dir gen-dir
                         :build-dir build-dir :out-bin out-bin
                         :entry-ns entry :capabilities caps
                         :resource-dirs resource-dirs})
            (build-console! {:kit-root kit :sysroot sr :gen-dir gen-dir
                             :build-dir build-dir :out-bin out-bin
                             :entry-ns entry :capabilities caps
                             :resource-dirs resource-dirs})))))))
