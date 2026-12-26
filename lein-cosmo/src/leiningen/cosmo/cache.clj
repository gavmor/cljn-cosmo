(ns leiningen.cosmo.cache
  "Imperative shell for verified shared cache, safe tar extraction,
  staging downloads, and per-artifact file locking."
  (:require [clojure.data.json :as json]
            [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str])
  (:import [java.io File]
           [java.net URI]
           [java.net.http HttpClient HttpClient$Redirect HttpRequest HttpResponse$BodyHandlers]
           [java.nio.channels FileChannel]
           [java.nio.file Files LinkOption Path Paths StandardCopyOption StandardOpenOption]
           [java.nio.file.attribute PosixFilePermission]
           [java.security MessageDigest]))

(defn default-cache-dir
  []
  (if-let [env-dir (System/getenv "CLJN_COSMO_CACHE")]
    (io/file env-dir)
    (let [xdg (or (System/getenv "XDG_CACHE_HOME")
                  (str (System/getProperty "user.home") "/.cache"))]
      (io/file xdg "cljn-cosmo"))))

(defn sha256-bytes
  [^bytes bs]
  (let [md (MessageDigest/getInstance "SHA-256")
        digest (.digest md bs)]
    (apply str (map #(format "%02x" (bit-and % 0xff)) digest))))

(defn sha256-file
  [^File f]
  (let [md (MessageDigest/getInstance "SHA-256")
        buf (byte-array 65536)]
    (with-open [is (io/input-stream f)]
      (loop []
        (let [n (.read is buf)]
          (when (pos? n)
            (.update md buf 0 n)
            (recur)))))
    (apply str (map #(format "%02x" (bit-and % 0xff)) (.digest md)))))

(defn delete-recursively!
  [^File f]
  (when (.exists f)
    (let [p (.toPath f)]
      (when (and (.isDirectory f) (not (Files/isSymbolicLink p)))
        (doseq [child (.listFiles f)]
          (delete-recursively! child))))
    (.delete f)))

(defn verified-entry?
  "Return true iff dir/.verified exists, parses as JSON, and its sha256 matches expected-sha."
  [^File dir expected-sha]
  (let [vf (io/file dir ".verified")]
    (when (.isFile vf)
      (try
        (let [data (json/read-str (slurp vf) :key-fn keyword)]
          (= (str/lower-case (str (:sha256 data "")))
             (str/lower-case (str expected-sha))))
        (catch Exception _ false)))))

(defn scan-cache
  "Scan cache-dir/kits/<ver>/<host>-<sha>/ and return {[ver host sha] dir-path} for verified entries."
  [^File cache-dir]
  (let [kits-root (io/file cache-dir "kits")]
    (if-not (.isDirectory kits-root)
      {}
      (into {}
            (for [^File ver-dir (.listFiles kits-root)
                  :when (.isDirectory ver-dir)
                  ^File entry-dir (.listFiles ver-dir)
                  :when (.isDirectory entry-dir)
                  :let [vf (io/file entry-dir ".verified")]
                  :when (.isFile vf)
                  :let [data (try (json/read-str (slurp vf) :key-fn keyword)
                                  (catch Exception _ nil))
                        ver (:kit_version data)
                        host (:host data)
                        sha (some-> (:sha256 data) str/lower-case)]
                  :when (and ver host sha (= ver (.getName ver-dir)))]
              [[ver host sha] (.getAbsolutePath entry-dir)])))))

(defn- check-tar-safety!
  "Inspect tarball listing before extraction:
  - reject absolute paths and '..' traversal
  - reject device nodes (c, b) and FIFOs (p)
  - reject symlinks/hardlinks whose resolved target escapes extraction root."
  [^File archive]
  (let [{:keys [exit out err]} (sh/sh "tar" "-tvzf" (.getAbsolutePath archive))]
    (when-not (zero? exit)
      (throw (ex-info (str "Failed to inspect archive " (.getName archive) ": " err)
                      {:code :kit/corrupt-archive})))
    (let [root-path (.normalize (Paths/get "/virtual-root" (make-array String 0)))]
      (doseq [line (str/split-lines out)
              :when (not (str/blank? line))]
        (let [mode-char (first line)]
          (when (#{\c \b \p} mode-char)
            (throw (ex-info (str "Refusing unsafe special node in archive: " line)
                            {:code :kit/unsafe-archive})))
          ;; Standard tar -tvzf format: mode owner/group size date time name [-> target | link to target]
          (let [parts (str/split line #"\s+" 6)
                name-field (nth parts 5 "")
                [entry-name link-target]
                (cond
                  (= mode-char \l)
                  (let [[n t] (str/split name-field #" -> " 2)] [n t])
                  (= mode-char \h)
                  (let [[n t] (str/split name-field #" link to " 2)] [n t])
                  :else [name-field nil])]
            (when (or (str/starts-with? entry-name "/")
                      (some #(= % "..") (str/split entry-name #"/")))
              (throw (ex-info (str "Refusing unsafe path in archive: " entry-name)
                              {:code :kit/unsafe-archive})))
            (when link-target
              (when (str/starts-with? link-target "/")
                (throw (ex-info (str "Refusing absolute link target in archive: " entry-name " -> " link-target)
                                {:code :kit/unsafe-archive})))
              (let [entry-parent (.getParent (.normalize (.resolve root-path entry-name)))
                    resolved (.normalize (.resolve (or entry-parent root-path) link-target))]
                (when-not (.startsWith resolved root-path)
                  (throw (ex-info (str "Refusing escaping link in archive: " entry-name " -> " link-target)
                                  {:code :kit/unsafe-archive})))))))))))

(defn- strip-setid-bits!
  [^File dir]
  (let [root (.toPath dir)]
    (with-open [stream (Files/walk root (make-array java.nio.file.FileVisitOption 0))]
      (doseq [^Path p (iterator-seq (.iterator stream))]
        (when-not (Files/isSymbolicLink p)
          (try
            (let [mode (Files/getAttribute p "unix:mode" (into-array LinkOption [LinkOption/NOFOLLOW_LINKS]))]
              (when (and (integer? mode) (not (zero? (bit-and mode 06000))))
                (Files/setAttribute p "unix:mode" (int (bit-and mode (bit-not 06000)))
                                    (into-array LinkOption [LinkOption/NOFOLLOW_LINKS]))))
            (catch UnsupportedOperationException _ nil)))))))

(defn safe-extract-tar!
  "Verify tarball entries for path traversal / escaping links / special nodes,
  extract into dest-dir, and strip setuid/setgid bits."
  [^File archive ^File dest-dir]
  (check-tar-safety! archive)
  (.mkdirs dest-dir)
  (let [{:keys [exit err]} (sh/sh "tar" "-xzf" (.getAbsolutePath archive)
                                  "-C" (.getAbsolutePath dest-dir)
                                  "--no-same-owner" "--no-same-permissions")]
    (when-not (zero? exit)
      (throw (ex-info (str "Failed to extract archive: " err)
                      {:code :kit/extract-failed}))))
  (strip-setid-bits! dest-dir)
  dest-dir)

(defn download-to-file!
  "Download http(s):// or file:// URL (or local path) to dest-file."
  [url ^File dest-file]
  (.mkdirs (.getParentFile dest-file))
  (cond
    (or (str/starts-with? url "http://") (str/starts-with? url "https://"))
    (let [client (-> (HttpClient/newBuilder)
                     (.followRedirects HttpClient$Redirect/NORMAL)
                     (.build))
          req (-> (HttpRequest/newBuilder (URI/create url))
                  (.GET)
                  (.build))
          resp (.send client req (HttpResponse$BodyHandlers/ofFile (.toPath dest-file)))]
      (when-not (<= 200 (.statusCode resp) 299)
        (throw (ex-info (str "HTTP " (.statusCode resp) " fetching " url)
                        {:code :kit/download-failed :status (.statusCode resp) :url url}))))

    (str/starts-with? url "file:")
    (io/copy (io/file (URI/create url)) dest-file)

    :else
    (io/copy (io/file url) dest-file))
  dest-file)

(defn load-release-manifest
  "Load kit-release.json from local path or URL; optionally verify expected SHA-256."
  [source expected-sha256]
  (let [tmp (File/createTempFile "cljn-cosmo-manifest-" ".json")]
    (try
      (download-to-file! source tmp)
      (when (and expected-sha256 (not (str/blank? expected-sha256)))
        (let [actual (sha256-file tmp)]
          (when-not (= (str/lower-case actual) (str/lower-case expected-sha256))
            (throw (ex-info (str "Release manifest SHA-256 mismatch: expected "
                                 expected-sha256 ", got " actual)
                            {:code :kit/checksum-mismatch
                             :expected expected-sha256
                             :actual actual})))))
      (let [parsed (json/read-str (slurp tmp) :key-fn keyword)]
        (cond-> parsed
          (map? (:hosts parsed))
          (update :hosts #(into {} (map (fn [[k v]] [(name k) v]) %)))))
      (finally
        (.delete tmp)))))

(def ^:private jvm-artifact-locks (java.util.concurrent.ConcurrentHashMap.))

(defn- jvm-lock-for [key]
  (.computeIfAbsent jvm-artifact-locks key
                    (reify java.util.function.Function
                      (apply [_ _] (Object.)))))

(defn target-dir-for
  [^File cache-dir kit-version host sha256]
  (io/file cache-dir "kits" kit-version (str host "-" (subs (str/lower-case sha256) 0 12))))

(defn install-artifact-atomically!
  "Download to private staging dir, verify SHA-256, safe-extract, acquire narrow
  per-artifact FileChannel lock, double-check .verified, clean any unverified
  leftover dir, and atomically move into cache."
  [^File cache-dir {:keys [kit-version host url sha256]}]
  (let [expected-sha (str/lower-case sha256)
        target-dir (target-dir-for cache-dir kit-version host expected-sha)
        locks-dir (io/file cache-dir "locks")
        staging-root (io/file cache-dir "staging")
        _ (.mkdirs locks-dir)
        _ (.mkdirs staging-root)
        _ (.mkdirs (.getParentFile target-dir))
        stage-dir (.toFile (Files/createTempDirectory (.toPath staging-root) "stage-" (make-array java.nio.file.attribute.FileAttribute 0)))]
    (try
      (let [archive (io/file stage-dir "kit.tar.gz")
            unpacked (io/file stage-dir "unpacked")]
        (download-to-file! url archive)
        (let [actual-sha (sha256-file archive)]
          (when-not (= actual-sha expected-sha)
            (throw (ex-info (str "Artifact SHA-256 mismatch for " url
                                 ": expected " expected-sha ", got " actual-sha)
                            {:code :kit/checksum-mismatch
                             :expected expected-sha
                             :actual actual-sha}))))
        (safe-extract-tar! archive unpacked)
        ;; Flatten single top-level kit/ directory if present.
        (let [top-kit (io/file unpacked "kit")
              install-src (if (.isDirectory top-kit) top-kit unpacked)
              lock-file (io/file locks-dir (str expected-sha ".lock"))]
          (locking (jvm-lock-for (.getAbsolutePath lock-file))
            (with-open [ch (FileChannel/open (.toPath lock-file)
                                             (into-array StandardOpenOption
                                                         [StandardOpenOption/CREATE
                                                          StandardOpenOption/WRITE]))]
              (let [flock (.lock ch)]
                (try
                  (if (verified-entry? target-dir expected-sha)
                    (.getAbsolutePath target-dir)
                    (let [sibling-tmp (.toFile (Files/createTempDirectory
                                                 (.toPath (.getParentFile target-dir))
                                                 ".installing-"
                                                 (make-array java.nio.file.attribute.FileAttribute 0)))]
                      (try
                        ;; Move install-src into sibling-tmp so final move is same-filesystem
                        (delete-recursively! sibling-tmp)
                        (Files/move (.toPath install-src) (.toPath sibling-tmp)
                                    (into-array StandardCopyOption [StandardCopyOption/REPLACE_EXISTING]))
                        ;; Write .verified inside sibling-tmp before publishing
                        (spit (io/file sibling-tmp ".verified")
                              (json/write-str {:kit_version kit-version
                                               :host host
                                               :sha256 expected-sha
                                               :url url}))
                        ;; Clean any unverified leftover target-dir (avoids ENOTEMPTY on POSIX)
                        (when (.exists target-dir)
                          (let [stale (io/file (.getParentFile target-dir)
                                               (str ".stale-" (System/nanoTime)))]
                            (Files/move (.toPath target-dir) (.toPath stale)
                                        (into-array StandardCopyOption [StandardCopyOption/REPLACE_EXISTING]))
                            (delete-recursively! stale)))
                        (try
                          (Files/move (.toPath sibling-tmp) (.toPath target-dir)
                                      (into-array StandardCopyOption [StandardCopyOption/ATOMIC_MOVE]))
                          (catch Exception _
                            (Files/move (.toPath sibling-tmp) (.toPath target-dir)
                                        (into-array StandardCopyOption [StandardCopyOption/REPLACE_EXISTING]))))
                        (.getAbsolutePath target-dir)
                        (finally
                          (when (.exists sibling-tmp)
                            (delete-recursively! sibling-tmp))))))
                  (finally
                    (.release flock))))))))
      (finally
        (delete-recursively! stage-dir)))))

(defn list-cache
  [^File cache-dir]
  (sort-by (juxt first second) (scan-cache cache-dir)))

(defn prune-cache!
  "Remove cached kit entries except those whose version is in keep-versions."
  [^File cache-dir keep-versions]
  (let [keep-set (set keep-versions)
        removed (atom [])]
    (doseq [[[ver _host _sha] path] (scan-cache cache-dir)]
      (when-not (contains? keep-set ver)
        (delete-recursively! (io/file path))
        (swap! removed conj path)))
    @removed))
