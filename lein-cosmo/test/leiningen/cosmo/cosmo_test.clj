(ns leiningen.cosmo.cosmo-test
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [clojure.test :refer [deftest is testing]]
            [leiningen.cosmo.build :as build]
            [leiningen.cosmo.cache :as cache]
            [leiningen.cosmo.doctor :as doctor]
            [leiningen.cosmo.package :as pkg]
            [leiningen.cosmo.plan :as plan]
            [leiningen.cosmo.sysroot :as sysroot]
            [leiningen.cosmo.ui-facade :as ui-facade])
  (:import [java.io File]
           [java.nio.file Files]
           [java.util.concurrent Executors Callable]))

(defn- temp-dir [prefix]
  (.toFile (Files/createTempDirectory prefix (make-array java.nio.file.attribute.FileAttribute 0))))

(defn- make-fake-kit! [^File root]
  (doseq [rel ["src/kit/manifest.jank"
               "src/kit/gui_events.jank"
               "cpp/gui_bridge.hpp"
               ".toolchain/host-jank/usr/local/bin/jank"
               ".cosmo-sysroot/lib/libjank-static-runtime.a"
               ".cosmo-sysroot/lib/libgc.a"
               ".cosmo-sysroot/lib/libcpptrace.a"]]
    (let [f (io/file root rel)]
      (.mkdirs (.getParentFile f))
      (spit f (str "stub:" rel))))
  (.setExecutable (io/file root ".toolchain/host-jank/usr/local/bin/jank") true)
  root)

(deftest parse-app-edn-test
  (testing "parses valid EDN without host jank"
    (let [m (plan/parse-app-edn "{:app/name \"demo\" :kit/version \"0.4.4\" :binaries [{:name \"demo\" :kind :console :entry demo.core}]}")]
      (is (= "0.4.4" (:kit/version m)))
      (is (= "demo" (:app/name m)))))
  (testing "rejects #= reader eval"
    (is (thrown? clojure.lang.ExceptionInfo
                 (plan/parse-app-edn "{:kit/version #=(str \"0.4.4\")}"))))
  (testing "extracts manifest from project.clj :cosmo map"
    (let [m (plan/extract-manifest {:name "my-app"
                                    :source-paths ["src"]
                                    :resource-paths ["resources"]
                                    :cosmo {:kit-version "0.4.4"
                                            :binaries [{:name "app" :kind :gui :entry 'my-app.core}]}})]
      (is (= "0.4.4" (:kit/version m)))
      (is (= "my-app" (:app/name m)))
      (is (= ["src"] (:source-paths m)))
      (is (= ["resources"] (:resource-paths m))))))

(deftest resolve-plan-test
  (let [good-sha (apply str (repeat 64 "a"))
        meta-map {:schema_version 1
                  :kit_version "0.4.4"
                  :hosts {"linux-x86_64" {:url "https://example.invalid/kit.tar.gz"
                                          :sha256 good-sha}}}]
    (testing "accumulates independent errors"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version ""}
                                    :release-meta {:kit_version "0.4.4" :hosts {}}
                                    :host "darwin-aarch64"
                                    :cache-entries {}
                                    :mode :prebuilt
                                    :offline? false})
            codes (set (map :code (:errors res)))]
        (is (false? (:ok? res)))
        (is (contains? codes :kit/missing-version))
        (is (contains? codes :kit/unsupported-host))))

    (testing "rejects malformed sha256 in release metadata"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version "0.4.4"}
                                    :release-meta {:kit_version "0.4.4"
                                                   :hosts {"linux-x86_64" {:url "https://x/y.tgz" :sha256 "not-hex"}}}
                                    :host "linux-x86_64"
                                    :cache-entries {}
                                    :mode :prebuilt
                                    :offline? false})]
        (is (false? (:ok? res)))
        (is (some #(= :kit/invalid-release-manifest (:code %)) (:errors res)))))

    (testing "uses warm cache offline"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version "0.4.4"}
                                    :release-meta meta-map
                                    :host "linux-x86_64"
                                    :cache-entries {["0.4.4" "linux-x86_64" good-sha] "/cache/kit"}
                                    :mode :prebuilt
                                    :offline? true})]
        (is (true? (:ok? res)))
        (is (= [:cache/use :build/app] (mapv first (:actions res))))))

    (testing "offline cache miss fails without falling back to source build"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version "0.4.4"}
                                    :release-meta meta-map
                                    :host "linux-x86_64"
                                    :cache-entries {}
                                    :mode :prebuilt
                                    :offline? true})]
        (is (false? (:ok? res)))
        (is (= :kit/offline-cache-miss (:code (first (:errors res)))))))

    (testing "cold online cache emits download-and-install then build/app"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version "0.4.4"}
                                    :release-meta meta-map
                                    :host "linux-x86_64"
                                    :cache-entries {}
                                    :mode :prebuilt
                                    :offline? false})]
        (is (true? (:ok? res)))
        (is (= [:artifact/download-and-install :build/app] (mapv first (:actions res))))))

    (testing "explicit :source mode succeeds without release-meta"
      (let [res (plan/resolve-plan {:app-manifest {:kit/version "0.4.4"}
                                    :release-meta nil
                                    :host "darwin-aarch64"
                                    :cache-entries {}
                                    :mode :source
                                    :offline? false})]
        (is (true? (:ok? res)))
        (is (= [:source/build] (mapv first (:actions res))))))))

(deftest package-cache-install-and-prune-test
  (let [tmp (temp-dir "lein-cosmo-test-")]
    (try
      (let [src-kit (make-fake-kit! (io/file tmp "src-kit"))
            dist-dir (io/file tmp "dist")
            cache-dir (io/file tmp "cache")
            packaged (pkg/package-kit! {:kit-root src-kit
                                        :out-dir dist-dir
                                        :version "0.4.4"
                                        :host "linux-x86_64"})
            rel-meta (cache/load-release-manifest (:manifest packaged) nil)
            artifact (assoc (get-in rel-meta [:hosts "linux-x86_64"])
                            :kit-version "0.4.4"
                            :host "linux-x86_64")]
        (testing "cold install populates verified cache"
          (let [installed (cache/install-artifact-atomically! cache-dir artifact)]
            (is (.isFile (io/file installed ".verified")))
            (is (.isFile (io/file installed "cpp/gui_bridge.hpp")))
            (is (= {["0.4.4" "linux-x86_64" (:sha256 packaged)] installed}
                   (cache/scan-cache cache-dir)))))

        (testing "corrupted checksum is rejected without poisoning cache"
          (let [bad-cache (io/file tmp "bad-cache")]
            (is (thrown-with-msg? clojure.lang.ExceptionInfo #"SHA-256 mismatch"
                                  (cache/install-artifact-atomically!
                                    bad-cache
                                    (assoc artifact :sha256 (apply str (repeat 64 "0"))))))
            (is (empty? (cache/scan-cache bad-cache)))))

        (testing "recovers from unverified non-empty leftover target_dir"
          (let [rec-cache (io/file tmp "rec-cache")
                tdir (cache/target-dir-for rec-cache "0.4.4" "linux-x86_64" (:sha256 packaged))]
            (.mkdirs tdir)
            (spit (io/file tdir "leftover.txt") "crashed")
            (let [installed (cache/install-artifact-atomically! rec-cache artifact)]
              (is (not (.exists (io/file installed "leftover.txt"))))
              (is (cache/verified-entry? (io/file installed) (:sha256 packaged))))))

        (testing "corrupted .verified JSON sha256 triggers reinstall"
          (let [corrupt-cache (io/file tmp "corrupt-cache")
                tdir (cache/target-dir-for corrupt-cache "0.4.4" "linux-x86_64" (:sha256 packaged))]
            (.mkdirs tdir)
            (spit (io/file tdir ".verified") (json/write-str {:sha256 (apply str (repeat 64 "f"))}))
            (is (false? (cache/verified-entry? tdir (:sha256 packaged))))
            (let [installed (cache/install-artifact-atomically! corrupt-cache artifact)]
              (is (true? (cache/verified-entry? (io/file installed) (:sha256 packaged)))))))

        (testing "concurrent cold-cache installs converge cleanly"
          (let [conc-cache (io/file tmp "conc-cache")
                pool (Executors/newFixedThreadPool 4)
                futs (mapv (fn [_]
                             (.submit pool ^Callable #(cache/install-artifact-atomically! conc-cache artifact)))
                           (range 4))
                paths (try (mapv #(.get %) futs) (finally (.shutdown pool)))]
            (is (= 1 (count (set paths))))
            (is (cache/verified-entry? (io/file (first paths)) (:sha256 packaged)))))

        (testing "prune removes unkept versions"
          (let [removed (cache/prune-cache! cache-dir ["9.9.9"])]
            (is (= 1 (count removed)))
            (is (empty? (cache/scan-cache cache-dir))))))
      (finally
        (cache/delete-recursively! tmp)))))

(deftest safe-extract-tar-security-test
  (let [tmp (temp-dir "lein-cosmo-tar-")]
    (try
      (testing "rejects path traversal entries"
        (let [evil (io/file tmp "evil.tar.gz")
              src (io/file tmp "payload.txt")]
          (spit src "boom")
          (sh/sh "tar" "-czf" (.getAbsolutePath evil) "-P" "--transform" "s|.*|../escape.txt|" (.getAbsolutePath src))
          (is (thrown-with-msg? clojure.lang.ExceptionInfo #"unsafe path"
                                (cache/safe-extract-tar! evil (io/file tmp "out1"))))))
      (testing "rejects escaping symlink entries"
        (let [evil (io/file tmp "sym.tar.gz")
              sdir (io/file tmp "sdir")
              link (io/file sdir "kit/badlink")]
          (.mkdirs (.getParentFile link))
          (Files/createSymbolicLink (.toPath link) (.toPath (io/file "../../../../etc/passwd"))
                                    (make-array java.nio.file.attribute.FileAttribute 0))
          (sh/sh "tar" "-czf" (.getAbsolutePath evil) "-C" (.getAbsolutePath sdir) "kit")
          (is (thrown-with-msg? clojure.lang.ExceptionInfo #"escaping link"
                                (cache/safe-extract-tar! evil (io/file tmp "out2"))))))
      (finally
        (cache/delete-recursively! tmp)))))

(deftest doctor-diagnostics-test
  (let [res (doctor/check-host {:which-fn #(when (= % "tar") "/usr/bin/tar")})]
    (is (false? (:ok? res)))
    (is (some #(and (= "g++" (:tool %)) (not (:ok? %)) (str/includes? (:hint %) "libstdc++-14-dev"))
              (:checks res)))))

(deftest ui-facade-gate-test
  (let [tmp (temp-dir "lein-cosmo-facade-")]
    (try
      (let [src (io/file tmp "src")]
        (.mkdirs src)
        (spit (io/file src "good.jank") "(ns good)\n(defn view [] (ui/text \"ok\"))")
        (is (:ok? (ui-facade/check-dir tmp "src")))

        (spit (io/file src "bad.jank") "(ns bad)\n(ui/tab_item_button \"+\")\n{:kind :action}\n(begin-tab-bar \"x\")")
        (let [res (ui-facade/check-dir tmp "src")
              rules (set (map :rule (:violations res)))]
          (is (false? (:ok? res)))
          (is (contains? rules :tab-item-button-banned))
          (is (contains? rules :raw-descriptor-literal))
          (is (contains? rules :raw-tab-outside-allowlist))))
      (finally
        (cache/delete-recursively! tmp))))

  (testing "stratified .ui-facade-views vs .ui-facade-panes vs unlisted shell"
    (let [tmp (temp-dir "lein-cosmo-stratified-")]
      (try
        (let [src (io/file tmp "src/studio")]
          (.mkdirs src)
          ;; Unlisted Path 2 shell/app-handlers: full native C++, ui.*, case/doseq allowed
          (spit (io/file src "core.jank")
                (str "(ns studio.core\n"
                     "  (:require [kit.ui-components :as uic])\n"
                     "  (:include \"plot_bridge.hpp\"))\n"
                     "(defn draw-plot! [xs] (doseq [x xs] (ui.text (str x))))\n"))
          ;; Path 2 imperative pane: allows ui.text + doseq, bans raw interactive ui.button
          (spit (io/file src "legacy_pane.jank")
                (str "(ns studio.legacy-pane)\n"
                     "(defn draw! [xs] (doseq [x xs] (ui.text (str x))))\n"))
          ;; Path 1 pure view: mentions banned forms only in docstring/comments,
          ;; and uses closures + for/doseq/case -> must PASS
          (spit (io/file src "views.jank")
                (str "(ns studio.views\n"
                     "  \"Pure Path 1 view: zero plot_bridge.hpp / (:include ...) / ui.text.\"\n"
                     "  (:require [kit.ui-facade :as facade]))\n"
                     ";; (:include \"plot_bridge.hpp\") (ui.button \"nope\")\n"
                     "(defn view-main [s]\n"
                     "  (doseq [x (:log s)] x)\n"
                     "  [:row (facade/benign :go \"Go\" {:cmd (fn [v] v) :on-change #(inc %)})\n"
                     "        (case (:mode s) :a \"A\" \"B\")\n"
                     "        (vec (for [p (:pts s)] [:text (str p)]))\n"
                     "        [:app/plot {:pts (:pts s)}]])\n"))
          (spit (io/file tmp ".ui-facade-panes") "# Path 2 pane\nsrc/studio/legacy_pane.jank\n")
          (spit (io/file tmp ".ui-facade-views") "# Path 1 pure view\nsrc/studio/views.jank\n")

          (let [res (ui-facade/check-dir tmp "src")]
            (is (:ok? res) (pr-str (:violations res))))

          ;; Violating Path 2 pane with raw ui.button fails :raw-widget-in-pane
          (spit (io/file src "legacy_pane.jank")
                "(ns studio.legacy-pane)\n(defn draw! [] (ui.button \"raw\"))\n")
          (let [res (ui-facade/check-dir tmp "src")]
            (is (false? (:ok? res)))
            (is (= #{:raw-widget-in-pane} (set (map :rule (:violations res))))))

          ;; Restore Path 2 pane, then inject architectural violations alongside
          ;; allowed closures and for/doseq/case into views.jank
          (spit (io/file src "legacy_pane.jank")
                "(ns studio.legacy-pane)\n(defn draw! [] (ui.text \"ok\"))\n")
          (spit (io/file src "views.jank")
                (str "(ns studio.views\n"
                     "  (:include \"plot_bridge.hpp\"))\n"
                     "(defn bad [xs k]\n"
                     "  (ui.text \"oops\")\n"
                     "  (for [x xs] x)\n"
                     "  (doseq [x xs] x)\n"
                     "  (case k :a 1 2)\n"
                     "  {:kind :action :cmd (fn [v] v) :on-change #(inc %)})\n"))
          (let [res (ui-facade/check-dir tmp "src")
                rules (set (map :rule (:violations res)))]
            (is (false? (:ok? res)))
            (is (= #{:native-interop-in-view :raw-ui-in-view :raw-descriptor-literal}
                   rules))))
        (finally
          (cache/delete-recursively! tmp))))))

(deftest sysroot-and-build-helpers-test
  (testing "extract-cmake-list parses parenthesised sources and strips comments"
    (let [cmake "add_library(\n  jank_common_lib STATIC\n  # comment foo.cpp\n  src/a.cpp\n  src/b.c\n)"
          files (sysroot/extract-cmake-list cmake "add_library(\n  jank_common_lib STATIC")]
      (is (= ["src/a.cpp" "src/b.c"] files))))
  (testing "write-modules-inc! maps generated cpp paths to JANK_MODULE entries"
    (let [tmp (temp-dir "lein-cosmo-mod-")]
      (try
        (let [f1 (io/file tmp "clojure/core.cpp")
              f2 (io/file tmp "portable_app/core.cpp")]
          (.mkdirs (.getParentFile f1))
          (.mkdirs (.getParentFile f2))
          (spit f1 "")
          (spit f2 "")
          (build/write-modules-inc! tmp)
          (let [inc-text (slurp (io/file tmp "modules.inc"))]
            (is (str/includes? inc-text "JANK_MODULE(\"clojure.core\", jank_load_clojure_core)"))
            (is (str/includes? inc-text "JANK_MODULE(\"portable-app.core\", jank_load_portable_app_core)"))))
        (finally
          (cache/delete-recursively! tmp))))))
