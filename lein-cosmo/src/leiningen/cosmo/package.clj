(ns leiningen.cosmo.package
  "Package a prebuilt kit tarball and versioned kit-release.json manifest
  (replaces scripts/package_kit.py)."
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [leiningen.cosmo.cache :as cache]
            [leiningen.cosmo.plan :as plan])
  (:import [java.io File]
           [java.nio.file Files Path StandardCopyOption]))

(def ^:private excluded-names
  #{".git" ".github" "__pycache__" ".pytest_cache" "target"})

(def ^:private required-relative-paths
  ["src/kit/manifest.jank"
   "cpp"
   ".toolchain/host-jank/usr/local/bin/jank"
   ".cosmo-sysroot/lib/libjank-static-runtime.a"
   ".cosmo-sysroot/lib/libgc.a"
   ".cosmo-sysroot/lib/libcpptrace.a"])

(def ^:private optional-relative-paths
  [".toolchain/cosmocc"
   "vendor/clojurenative/compiler+runtime/include"
   "vendor/clojurenative/compiler+runtime/src/jank/clojure"
   "vendor/clojurenative/compiler+runtime/third-party/bdwgc/include"
   "vendor/clojurenative/compiler+runtime/third-party/folly"
   "vendor/clojurenative/compiler+runtime/third-party/immer"
   "vendor/clojurenative/compiler+runtime/third-party/cpptrace/include"
   "vendor/clojurenative/compiler+runtime/third-party/nanobench/include"
   "vendor/clojurenative/compiler+runtime/third-party/boost-preprocessor/include"
   "vendor/clojurenative/compiler+runtime/third-party/boost-multiprecision/include"
   "vendor/clojurenative/compiler+runtime/third-party/boost-process/include"
   "vendor/clojurenative/compiler+runtime/third-party/stduuid/include"
   "vendor/clojurenative/compiler+runtime/third-party/zip/src"
   "vendor/clojurenative/compiler+runtime/third-party/json/include"
   "vendor/gui"
   "vendor/net"
   "vendor/json"
   "vendor/image"
   "vendor/palanteer"])

(defn- copy-filtered!
  [^File src ^File dst]
  (let [sp (.toPath src)]
    (cond
      (excluded-names (.getName src)) nil
      (Files/isSymbolicLink sp)
      (do
        (.mkdirs (.getParentFile dst))
        (Files/createSymbolicLink (.toPath dst) (Files/readSymbolicLink sp)
                                  (make-array java.nio.file.attribute.FileAttribute 0)))
      (.isDirectory src)
      (do
        (.mkdirs dst)
        (doseq [^File child (.listFiles src)]
          (copy-filtered! child (io/file dst (.getName child)))))
      (.isFile src)
      (do
        (.mkdirs (.getParentFile dst))
        (Files/copy sp (.toPath dst)
                    (into-array StandardCopyOption [StandardCopyOption/REPLACE_EXISTING
                                                    StandardCopyOption/COPY_ATTRIBUTES]))))))

(defn- detect-capabilities [^File kit-root]
  (let [syslib (io/file kit-root ".cosmo-sysroot/lib")]
    (cond-> ["ui/core"]
      (.isDirectory (io/file kit-root "vendor/gui/implot")) (conj "ui/plots")
      (.isDirectory (io/file kit-root "vendor/gui/imnodes")) (conj "ui/nodes")
      (.isFile (io/file kit-root "cpp/kit_test_driver.cpp")) (conj "ui/test-driver")
      (and (.isFile (io/file syslib "libmbedtls.a"))
           (.isFile (io/file syslib "libada.a"))) (conj "net/http")
      (.isFile (io/file syslib "libyyjson.a")) (conj "data/json")
      (.isFile (io/file kit-root "vendor/image/stb_image.h")) (conj "media/image")
      (.isFile (io/file kit-root "vendor/gui/imgui-file-dialog/ImGuiFileDialog.cpp")) (conj "ui/file-dialog")
      (.isFile (io/file kit-root "vendor/gui/imwindow/ImWindow/ImwWindowManager.cpp")) (conj "ui/imwindow"))))

(defn package-kit!
  "Bundle kit-root into out-dir/cljn-cosmo-kit-<version>-<host>.tar.gz and
  out-dir/kit-release.json."
  [{:keys [kit-root out-dir version host base-url abi]
    :or {abi "gui-bridge-v1"}}]
  (let [kit-dir (io/file kit-root)
        out (io/file out-dir)
        missing (filter #(not (.exists (io/file kit-dir %))) required-relative-paths)]
    (when (seq missing)
      (throw (ex-info (str "Missing required kit files for packaging: " (str/join ", " missing))
                      {:code :kit/incomplete-source :missing (vec missing)})))
    (.mkdirs out)
    (let [stage (.toFile (Files/createTempDirectory "cljn-cosmo-pkg-"
                                                    (make-array java.nio.file.attribute.FileAttribute 0)))]
      (try
        (let [kit-stage (io/file stage "kit")]
          (.mkdirs kit-stage)
          (doseq [rel (concat ["project.clj" "deps.edn" "deps" "src" "lib" "cpp"
                               ".toolchain/host-jank" ".cosmo-sysroot"]
                              optional-relative-paths)
                  :let [src (io/file kit-dir rel)]
                  :when (.exists src)]
            (copy-filtered! src (io/file kit-stage rel)))
          (let [archive-name (str "cljn-cosmo-kit-" version "-" host ".tar.gz")
                archive-file (io/file out archive-name)
                {:keys [exit err]} (sh/sh "tar" "-czf" (.getAbsolutePath archive-file)
                                          "-C" (.getAbsolutePath stage) "kit")]
            (when-not (zero? exit)
              (throw (ex-info (str "tar failed while packaging kit: " err)
                              {:code :kit/package-failed})))
            (let [sha (cache/sha256-file archive-file)
                  url (if (and base-url (not (str/blank? base-url)))
                        (str (str/replace base-url #"/+$" "") "/" archive-name)
                        (.toString (.toURI archive-file)))
                  manifest-file (io/file out "kit-release.json")
                  existing (when (.isFile manifest-file)
                             (json/read-str (slurp manifest-file) :key-fn keyword))
                  hosts (assoc (or (:hosts existing) {})
                               host {:archive archive-name
                                     :url url
                                     :sha256 sha
                                     :abi abi
                                     :capabilities (detect-capabilities kit-dir)})
                  manifest {:schema_version plan/schema-version
                            :kit_version version
                            :hosts hosts}]
              (spit manifest-file (json/write-str manifest))
              {:archive (.getAbsolutePath archive-file)
               :manifest (.getAbsolutePath manifest-file)
               :sha256 sha
               :version version
               :host host})))
        (finally
          (cache/delete-recursively! stage))))))
