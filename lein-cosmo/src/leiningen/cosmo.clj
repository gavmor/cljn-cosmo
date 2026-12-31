(ns leiningen.cosmo
  "Leiningen plugin entrypoint for ClojureNative -> Cosmopolitan APE builds.

  Subcommands:
    lein cosmo doctor [--source-build]
    lein cosmo build [app-dir] [--offline] [--source-build] [--release-manifest PATH]
                     [--manifest-sha256 HEX] [--cache-dir DIR] [--host HOST]
    lein cosmo cache list|prune [--keep-version VER] [--cache-dir DIR]
    lein cosmo check-ui-facade [app-dir] [src-dir]
    lein cosmo fetch [all|host-jank|vendor|gui|net|json]
    lein cosmo sysroot [all|base|net|json|runtime|patch]
    lein cosmo emit <main-ns> [--gen-dir DIR]
    lein cosmo build-console <entry-ns> [--gen-dir DIR] [--build-dir DIR] [--out-bin FILE] [--caps CAPS]
    lein cosmo build-gui <entry-ns> [--gen-dir DIR] [--build-dir DIR] [--out-bin FILE] [--caps CAPS]
    lein cosmo package --out-dir DIR --version VER [--host HOST] [--base-url URL]"
  (:require [clojure.java.io :as io]
            [clojure.string :as str]
            [leiningen.cosmo.build :as build]
            [leiningen.cosmo.cache :as cache]
            [leiningen.cosmo.doctor :as doctor]
            [leiningen.cosmo.fetch :as fetch]
            [leiningen.cosmo.package :as pkg]
            [leiningen.cosmo.plan :as plan]
            [leiningen.cosmo.sysroot :as sysroot]
            [leiningen.cosmo.ui-facade :as ui-facade])
  (:import [java.io File]))

(defn- parse-opts
  "Simple flag parser returning {:positional [...] :opts {:flag val}}."
  [args value-flags]
  (loop [xs args pos [] opts {}]
    (if-let [a (first xs)]
      (cond
        (contains? value-flags a)
        (recur (nnext xs) pos (assoc opts (keyword (subs a 2)) (second xs)))

        (str/starts-with? a "--")
        (recur (next xs) pos (assoc opts (keyword (subs a 2)) true))

        :else
        (recur (next xs) (conj pos a) opts))
      {:positional pos :opts opts})))

(defn- fail! [msg]
  (binding [*out* *err*]
    (println msg))
  (System/exit 1))

(defn- load-app-manifest [project ^File app-dir]
  (let [app-edn (io/file app-dir "app.edn")]
    (cond
      (.isFile app-edn) (plan/parse-app-edn (slurp app-edn))
      (:cosmo project) (plan/extract-manifest project)
      :else (throw (ex-info (str "No app.edn in " (.getAbsolutePath app-dir)
                                 " and no :cosmo map in project.clj")
                            {:code :kit/missing-manifest})))))

(defn- default-release-manifest-url [kit-version]
  (str "https://github.com/gavmor/cljn-cosmo/releases/download/v"
       kit-version "/kit-release.json"))

(defn- cmd-doctor [args]
  (let [{:keys [opts]} (parse-opts args #{})
        res (doctor/check-host {:source-build? (boolean (:source-build opts))})]
    (println "host:" (:host res))
    (doseq [{:keys [tool ok? path hint]} (:checks res)]
      (if ok?
        (println (format "  [ok] %s (%s)" tool path))
        (println (format "  [missing] %s — %s" tool hint))))
    (when-not (:ok? res)
      (fail! "Host prerequisites missing."))))

(defn- cmd-build [project args]
  (let [{:keys [positional opts]}
        (parse-opts args #{"--release-manifest" "--manifest-sha256" "--cache-dir" "--host" "--kit-root"})
        app-dir (io/file (or (first positional) (:root project) "."))
        source-build? (boolean (:source-build opts))
        offline? (boolean (:offline opts))
        host (or (:host opts) (plan/detect-host))
        cache-dir (io/file (or (:cache-dir opts) (cache/default-cache-dir)))
        doc (doctor/check-host {:source-build? source-build?})]
    (when-not (:ok? doc)
      (doseq [{:keys [tool ok? hint]} (:checks doc) :when (not ok?)]
        (binding [*out* *err*] (println (str "missing " tool ": " hint))))
      (fail! "Host prerequisites missing."))
    (let [manifest (load-app-manifest project app-dir)
          kit-ver (:kit/version manifest)
          release-meta (when-not source-build?
                         (let [src (or (:release-manifest opts)
                                       (System/getenv "CLJN_COSMO_RELEASE_MANIFEST")
                                       (when kit-ver (default-release-manifest-url kit-ver)))]
                           (when src
                             (try
                               (cache/load-release-manifest src (:manifest-sha256 opts))
                               (catch Exception e
                                 (if offline?
                                   nil
                                   (throw e)))))))
          cache-entries (cache/scan-cache cache-dir)
          p (plan/resolve-plan {:app-manifest manifest
                                :release-meta release-meta
                                :host host
                                :cache-entries cache-entries
                                :mode (if source-build? :source :prebuilt)
                                :offline? offline?})]
      (when-not (:ok? p)
        (doseq [{:keys [code message hint]} (:errors p)]
          (binding [*out* *err*]
            (println (str "[" (name code) "] " message))
            (when hint (println (str "  hint: " hint)))))
        (fail! "Build plan failed."))
      (let [kit-root (atom (io/file (or (:kit-root opts) (:root project) ".")))]
        (doseq [[action payload] (:actions p)]
          (case action
            :cache/use
            (do
              (println "using cached prebuilt kit:" (:path payload))
              (reset! kit-root (io/file (:path payload))))

            :artifact/download-and-install
            (do
              (println "installing prebuilt kit" (:kit-version payload) "(" (:host payload) ")...")
              (let [installed (cache/install-artifact-atomically! cache-dir payload)]
                (println "installed kit at:" installed)
                (reset! kit-root (io/file installed))))

            :source/build
            (do
              (println "running explicit source build for kit" (:kit-version payload))
              (fetch/fetch-all! @kit-root)
              (sysroot/build-all! @kit-root)
              (build/build-app! {:kit-root @kit-root :app-dir app-dir :manifest manifest :prebuilt? false}))

            :build/app
            (build/build-app! {:kit-root @kit-root :app-dir app-dir :manifest manifest :prebuilt? true})))))))

(defn- cmd-cache [args]
  (let [[sub & rest-args] args
        {:keys [opts]} (parse-opts rest-args #{"--cache-dir" "--keep-version"})
        cache-dir (io/file (or (:cache-dir opts) (cache/default-cache-dir)))]
    (case sub
      "list"
      (let [entries (cache/list-cache cache-dir)]
        (if (empty? entries)
          (println "cache empty:" (.getAbsolutePath cache-dir))
          (doseq [[[ver host sha] path] entries]
            (println (format "%s  %s  %s  %s" ver host (subs sha 0 12) path)))))

      "prune"
      (let [keep (when-let [k (:keep-version opts)] [k])
            removed (cache/prune-cache! cache-dir keep)]
        (println (format "pruned %d cached kit(s)" (count removed))))

      (fail! "Usage: lein cosmo cache list|prune [--keep-version VER] [--cache-dir DIR]"))))

(defn- cmd-check-ui-facade [project args]
  ;; Reusable workflow runs lein from the kit checkout, so the
  ;; app root must be explicit or the gate scans kit src.
  (let [[app-root src-rel]
        (cond
          (>= (count args) 2) [(io/file (first args)) (second args)]
          (and (= 1 (count args))
               (.isDirectory (io/file (first args)))
               (or (.isFile (io/file (first args) "app.edn"))
                   (.isFile (io/file (first args) ".ui-facade-allow"))))
          [(io/file (first args)) "src"]
          :else [(io/file (or (:root project) "."))
                 (or (first args) "src")])
        {:keys [ok? violations]} (ui-facade/check-dir app-root src-rel)]
    (if ok?
      (println "UI facade gate: ok")
      (do
        (doseq [{:keys [rule file line text]} violations]
          (println (format "UI facade gate [%s] %s:%d: %s" (name rule) file line text)))
        (fail! "UI facade gate failed.")))))

(defn- cmd-fetch [project args]
  (let [root (io/file (or (:root project) "."))
        what (or (first args) "all")]
    (case what
      "all" (fetch/fetch-all! root)
      "host-jank" (fetch/fetch-host-jank! root)
      "vendor" (fetch/fetch-vendor! root)
      "gui" (fetch/fetch-gui! root)
      "test-engine" (fetch/fetch-test-engine! root)
      "net" (fetch/fetch-net! root)
      "json" (fetch/fetch-json! root)
      "image" (fetch/fetch-image! root)
      "palanteer" (fetch/fetch-palanteer! root)
      (fail! (str "Unknown fetch target: " what)))))

(defn- cmd-sysroot [project args]
  (let [root (io/file (or (:root project) "."))
        what (or (first args) "all")]
    (case what
      "all" (sysroot/build-all! root)
      "base" (sysroot/build-base-sysroot! root)
      "net" (sysroot/build-net! root)
      "json" (sysroot/build-json! root)
      "patch" (sysroot/patch-vendor! (io/file root "vendor/clojurenative/compiler+runtime"))
      "runtime" (sysroot/build-runtime! root (io/file root ".cosmo-sysroot")
                                        (io/file root "vendor/clojurenative/compiler+runtime"))
      (fail! (str "Unknown sysroot target: " what)))))

(defn- cmd-emit [project args]
  (let [{:keys [positional opts]} (parse-opts args #{"--gen-dir" "--app-dir" "--source-paths"})
        main-ns (first positional)
        root (io/file (or (:root project) "."))]
    (when-not main-ns (fail! "Usage: lein cosmo emit <main-ns> [--gen-dir DIR]"))
    (build/emit-cpp! {:kit-root root
                      :app-dir (io/file (or (:app-dir opts) root))
                      :main-ns main-ns
                      :source-paths (when-let [sp (:source-paths opts)]
                                      (str/split sp #":"))
                      :gen-dir (or (:gen-dir opts) (System/getenv "GEN_DIR")
                                   (.getAbsolutePath (io/file root "target/gen-cpp")))})))

(defn- cmd-build-single [kind project args]
  (let [{:keys [positional opts]} (parse-opts args #{"--gen-dir" "--build-dir" "--out-bin" "--caps"})
        root (io/file (or (:root project) "."))
        entry-ns (or (first positional) (if (= kind :gui) "app.core" "portable-app.core"))
        caps-str (or (:caps opts) (System/getenv "KIT_CAPABILITIES")
                     (if (= kind :gui) "ui/core,ui/plots,ui/nodes" ""))
        caps (vec (remove str/blank? (str/split caps-str #",")))
        params {:kit-root root
                :sysroot (or (System/getenv "SYSROOT") (.getAbsolutePath (io/file root ".cosmo-sysroot")))
                :gen-dir (or (:gen-dir opts) (System/getenv "GEN_DIR")
                             (.getAbsolutePath (io/file root (if (= kind :gui) "target/gen-gui" "target/gen-cpp"))))
                :build-dir (or (:build-dir opts) (System/getenv "BUILD_DIR")
                               (.getAbsolutePath (io/file root (if (= kind :gui) "target/gui-obj" "target/cosmo-obj"))))
                :out-bin (or (:out-bin opts) (System/getenv "OUT_BIN")
                             (.getAbsolutePath (io/file root (if (= kind :gui) "target/jank-implot.com" "target/portable-app.com"))))
                :entry-ns entry-ns
                :capabilities caps}]
    (if (= kind :gui)
      (build/build-gui! params)
      (build/build-console! params))))

(defn- cmd-package [project args]
  (let [{:keys [opts]} (parse-opts args #{"--kit-root" "--out-dir" "--version" "--host" "--base-url" "--abi"})
        root (or (:kit-root opts) (:root project) ".")
        out-dir (or (:out-dir opts) (str root "/target/kit-dist"))
        version (or (:version opts) (:version project))
        host (or (:host opts) (plan/detect-host))
        res (pkg/package-kit! {:kit-root root
                               :out-dir out-dir
                               :version version
                               :host host
                               :base-url (:base-url opts)
                               :abi (or (:abi opts) "gui-bridge-v1")})]
    (println "packaged:" (:archive res))
    (println "manifest:" (:manifest res))
    (println "sha256:  " (:sha256 res))))

(defn cosmo
  "ClojureNative -> Cosmopolitan APE kit task."
  [project & args]
  (try
    (let [[sub & rest-args] args]
      (case sub
        "doctor" (cmd-doctor rest-args)
        "build" (cmd-build project rest-args)
        "cache" (cmd-cache rest-args)
        "check-ui-facade" (cmd-check-ui-facade project rest-args)
        "fetch" (cmd-fetch project rest-args)
        "sysroot" (cmd-sysroot project rest-args)
        "emit" (cmd-emit project rest-args)
        "build-console" (cmd-build-single :console project rest-args)
        "build-gui" (cmd-build-single :gui project rest-args)
        "package" (cmd-package project rest-args)
        (fail! "Usage: lein cosmo <doctor|build|cache|check-ui-facade|fetch|sysroot|emit|build-console|build-gui|package> [args...]")))
    (catch clojure.lang.ExceptionInfo e
      (fail! (str "error: " (.getMessage e))))))
