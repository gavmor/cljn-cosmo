(ns leiningen.cosmo.fetch
  "Fetch pinned upstream sources and host jank compiler for explicit kit source builds
  (replaces scripts/fetch-{host-jank,vendor,gui,net,json}.sh)."
  (:refer-clojure :exclude [run!])
  (:require [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [leiningen.cosmo.cache :as cache])
  (:import [java.io File]))

(def pins
  {:clojurenative
   {:repo "https://github.com/clojurenative/clojurenative.git"
    :rev "046a4a0cdb4563c480b637bd56388d1627440bee"
    :submodules ["compiler+runtime/third-party/bdwgc"
                 "compiler+runtime/third-party/folly"
                 "compiler+runtime/third-party/immer"
                 "compiler+runtime/third-party/cpptrace"
                 "compiler+runtime/third-party/boost-multiprecision"
                 "compiler+runtime/third-party/boost-preprocessor"
                 "compiler+runtime/third-party/boost-process"
                 "compiler+runtime/third-party/stduuid"
                 "compiler+runtime/third-party/zip"
                 "compiler+runtime/third-party/json"]}
   :gui
   [["cosmo-sokol" "https://github.com/gavmor/cosmo-sokol" "c173eec2b79ab9a64bb404d2404c6140003f0048"]
    ["sokol" "https://github.com/floooh/sokol" "eaa1ca79a4004750e58cb51e0100d27f23e3e1ff"]
    ["imgui" "https://github.com/ocornut/imgui" "f401021d5a5d56fe2304056c391e78f81c8d4b8f"]
    ["implot" "https://github.com/epezent/implot" "v0.17"]
    ["imnodes" "https://github.com/Nelarius/imnodes" "2d0c280b07b2f62b120034811cc6e41251673961"]
    ["imsearch" "https://github.com/GuusKemperman/imsearch" "135611511230f58e2a85eef1a21c88be305dd892"]
    ["imgui-knobs" "https://github.com/altschuler/imgui-knobs" "6b4b5923129c1e8fa4cd30f8c59439643d44f22f"]
    ["imgui-toggle" "https://github.com/cmdwtf/imgui_toggle" "7c8898099a7ed84946dcaefd910e2ef983494fa1"]
    ["imgui-file-dialog" "https://github.com/aiekick/ImGuiFileDialog" "ee77f190861193a995435c388682f1512f6fd29a"]
    ["imwindow" "https://github.com/gavmor/ImWindow" "4af3ec111e08831f5b558a77038a4d175ad6a778"]]
   :net
   {:mbedtls-ver "3.6.8"
    :httplib {:url "https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.72.0/httplib.h"
              :sha256 "f80415b523826eba32ce12cbcea998e90b0af70074216335baa1b61c677e5ed6"}
    :ada-h {:url "https://github.com/ada-url/ada/releases/download/v4.1.1/ada.h"
            :sha256 "99fa32a2e31a61e17598775d9166d7e5b7e648b31e5f4b3b27de59dfb2951bf3"}
    :ada-cpp {:url "https://github.com/ada-url/ada/releases/download/v4.1.1/ada.cpp"
              :sha256 "e693ea65504493eda3a8bbdd0453819256dcace6a50a0f46a8ab1db330f2e98a"}
    :cacert-url "https://curl.se/ca/cacert.pem"}
   :image
   {:stb-image-h {:url "https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_image.h"
                  :sha256 "dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020"}
    :stb-image-write-h {:url "https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/stb_image_write.h"
                        :sha256 "5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b"}
    ;; At the stb pin above, the resizer lives under deprecated/ (v2.18);
    ;; newer versions moved to the nothings/stb_image_resize repo.
    :stb-image-resize2-h {:url "https://raw.githubusercontent.com/nothings/stb/21866938dc8288aec83f31bb02e655a0d3847cd7/deprecated/stb_image_resize2.h"
                          :sha256 "771c1eb7193fe0682f7cadd6040e906ce625d32cba311e2274c6b09a2875179e"}}
   :test-engine
   ["imgui-test-engine" "https://github.com/ocornut/imgui_test_engine" "v1.91.5"]
   :json
   {:yyjson-h {:url "https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/src/yyjson.h"
               :sha256 "ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca"}
    :yyjson-c {:url "https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/src/yyjson.c"
               :sha256 "d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e"}}
   :palanteer
   {:palanteer-h {:url "https://raw.githubusercontent.com/dfeneyrou/palanteer/a5dc7d0045f817b8986e4a08b5ee0d39b8ee73f5/c++/palanteer.h"
                  :sha256 "79731e7fec54014711d526e18427526687b8632fb2c2a8b7be6c4e60375f83ad"}}})

(defn- run! [& cmd]
  (let [{:keys [exit out err]} (apply sh/sh cmd)]
    (when-not (zero? exit)
      (throw (ex-info (str "Command failed (" exit "): " (str/join " " cmd) "\n" out err)
                      {:cmd cmd :exit exit})))
    out))

(defn- fetch-verified-file! [url ^File out expected-sha]
  (if (and (.isFile out)
           (or (nil? expected-sha)
               (= (cache/sha256-file out) (str/lower-case expected-sha))))
    (println "cached" (.getName out))
    (do
      (println "fetching" (.getName out))
      (cache/download-to-file! url out)
      (when expected-sha
        (let [actual (cache/sha256-file out)]
          (when-not (= actual (str/lower-case expected-sha))
            (.delete out)
            (throw (ex-info (str "SHA-256 mismatch for " (.getName out)
                                 ": expected " expected-sha ", got " actual)
                            {:code :kit/checksum-mismatch}))))))))

(defn fetch-host-jank! [^File root]
  (let [dest (io/file root ".toolchain/host-jank")
        jank-bin (io/file dest "usr/local/bin/jank")
        codename (or (System/getenv "JANK_PPA_CODENAME") "noble")
        tmp-dir (io/file root "target/tmp")]
    (.mkdirs tmp-dir)
    (if (.canExecute jank-bin)
      (println "host jank already present:" (.getAbsolutePath jank-bin))
      (let [idx-file (io/file tmp-dir "jank-ppa-Packages")
            _ (cache/download-to-file!
                (str "https://ppa.jank-lang.org/dists/" codename "/main/binary-amd64/Packages")
                idx-file)
            idx-text (slurp idx-file)
            filename (second (re-find #"(?m)^Filename:\s*(\S+)" idx-text))
            sha256 (second (re-find #"(?m)^SHA256:\s*([0-9a-fA-F]{64})" idx-text))
            _ (when-not (and filename sha256)
                (throw (ex-info "Could not parse jank PPA Packages index" {})))
            deb (io/file tmp-dir "jank-host.deb")]
        (fetch-verified-file! (str "https://ppa.jank-lang.org/" filename) deb sha256)
        (.mkdirs dest)
        (run! "dpkg-deb" "-x" (.getAbsolutePath deb) (.getAbsolutePath dest))
        (.delete deb)
        (run! (.getAbsolutePath jank-bin) "print-binary-version")
        (println "host jank ready:" (.getAbsolutePath jank-bin))))))

(defn fetch-vendor! [^File root]
  (let [{:keys [repo rev submodules]} (:clojurenative pins)
        pin (or (System/getenv "JANK_PIN") rev)
        dest (io/file (or (System/getenv "JANK_SRC_DIR")
                          (.getAbsolutePath (io/file root "vendor/clojurenative"))))]
    (when-not (.isDirectory (io/file dest ".git"))
      (.mkdirs (.getParentFile dest))
      (run! "git" "clone" repo (.getAbsolutePath dest)))
    (try
      (run! "git" "-C" (.getAbsolutePath dest) "fetch" "--depth" "1" "origin" pin)
      (catch Exception _
        (run! "git" "-C" (.getAbsolutePath dest) "fetch" "origin")))
    (run! "git" "-C" (.getAbsolutePath dest) "checkout" "-q" pin)
    (apply run! "git" "-C" (.getAbsolutePath dest) "submodule" "update" "--init" "--depth" "1" submodules)
    (println "vendored clojurenative @" pin)))

(defn fetch-gui! [^File root]
  (let [gui-root (io/file root "vendor/gui")]
    (.mkdirs gui-root)
    (doseq [[name url ref] (:gui pins)]
      (let [dir (io/file gui-root name)]
        (when-not (.isDirectory (io/file dir ".git"))
          (run! "git" "clone" "-q" "--filter=blob:none" url (.getAbsolutePath dir)))
        (try (run! "git" "-C" (.getAbsolutePath dir) "fetch" "-q" "origin" ref)
             (catch Exception _ nil))
        (run! "git" "-C" (.getAbsolutePath dir) "checkout" "-q" ref)
        (println name (str/trim (run! "git" "-C" (.getAbsolutePath dir) "rev-parse" "--short" "HEAD")))))))

(defn fetch-test-engine!
  "Fetch pinned ocornut/imgui_test_engine (v1.91.5, Dear ImGui Test Engine License).
  Opt-in only for :ui/imgui-test-engine test builds."
  [^File root]
  (let [gui-root (io/file root "vendor/gui")
        [name url ref] (:test-engine pins)
        dir (io/file gui-root name)]
    (.mkdirs gui-root)
    (when-not (.isDirectory (io/file dir ".git"))
      (run! "git" "clone" "-q" "--filter=blob:none" url (.getAbsolutePath dir)))
    (try (run! "git" "-C" (.getAbsolutePath dir) "fetch" "-q" "--tags" "origin" ref)
         (catch Exception _ nil))
    (run! "git" "-C" (.getAbsolutePath dir) "checkout" "-q" ref)
    (println name (str/trim (run! "git" "-C" (.getAbsolutePath dir) "rev-parse" "--short" "HEAD")))))

(defn fetch-net! [^File root]
  (let [dest (io/file root "vendor/net")
        tmp (io/file root "target/tmp")
        {:keys [mbedtls-ver httplib ada-h ada-cpp cacert-url]} (:net pins)]
    (.mkdirs dest)
    (.mkdirs tmp)
    (if (.isFile (io/file dest "mbedtls/include/mbedtls/ssl.h"))
      (println (str "cached mbedtls-" mbedtls-ver))
      (let [tbz (io/file tmp (str "mbedtls-" mbedtls-ver ".tar.bz2"))]
        (println (str "fetching mbedtls-" mbedtls-ver))
        (cache/download-to-file!
          (str "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-"
               mbedtls-ver "/mbedtls-" mbedtls-ver ".tar.bz2")
          tbz)
        (cache/delete-recursively! (io/file dest "mbedtls"))
        (cache/delete-recursively! (io/file dest (str "mbedtls-" mbedtls-ver)))
        (run! "tar" "-xjf" (.getAbsolutePath tbz) "-C" (.getAbsolutePath dest))
        (.renameTo (io/file dest (str "mbedtls-" mbedtls-ver)) (io/file dest "mbedtls"))
        (.delete tbz)))
    (fetch-verified-file! (:url httplib) (io/file dest "httplib.h") (:sha256 httplib))
    (fetch-verified-file! (:url ada-h) (io/file dest "ada.h") (:sha256 ada-h))
    (fetch-verified-file! (:url ada-cpp) (io/file dest "ada.cpp") (:sha256 ada-cpp))
    (let [ca (io/file dest "cacert.pem")]
      (if (or (not (.isFile ca)) (zero? (.length ca)) (= "1" (System/getenv "FORCE_CA")))
        (do (println "fetching cacert.pem") (cache/download-to-file! cacert-url ca))
        (println "cached cacert.pem")))))

(defn fetch-json! [^File root]
  (let [dest (io/file root "vendor/json")
        {:keys [yyjson-h yyjson-c]} (:json pins)]
    (.mkdirs dest)
    (fetch-verified-file! (:url yyjson-h) (io/file dest "yyjson.h") (:sha256 yyjson-h))
    (fetch-verified-file! (:url yyjson-c) (io/file dest "yyjson.c") (:sha256 yyjson-c))))

(defn fetch-image! [^File root]
  (let [dest (io/file root "vendor/image")
        {:keys [stb-image-h stb-image-write-h stb-image-resize2-h]} (:image pins)]
    (.mkdirs dest)
    (fetch-verified-file! (:url stb-image-h) (io/file dest "stb_image.h") (:sha256 stb-image-h))
    (fetch-verified-file! (:url stb-image-write-h) (io/file dest "stb_image_write.h") (:sha256 stb-image-write-h))
    (fetch-verified-file! (:url stb-image-resize2-h) (io/file dest "stb_image_resize2.h") (:sha256 stb-image-resize2-h))))

(defn fetch-palanteer! [^File root]
  (let [dest (io/file root "vendor/palanteer")
        {:keys [palanteer-h]} (:palanteer pins)]
    (.mkdirs dest)
    (fetch-verified-file! (:url palanteer-h) (io/file dest "palanteer.h") (:sha256 palanteer-h))))

(defn fetch-all! [^File root]
  (fetch-host-jank! root)
  (fetch-vendor! root)
  (fetch-gui! root)
  (fetch-net! root)
  (fetch-json! root)
  (fetch-image! root)
  (fetch-palanteer! root))
