(ns leiningen.cosmo.plan
  "Functional core for prebuilt kit resolution and manifest validation.
  Pure data in, pure plan or accumulated errors out — no filesystem or network IO."
  (:require [clojure.edn :as edn]
            [clojure.string :as str]))

(def schema-version 1)

(defn detect-host
  "Normalize JVM os.name and os.arch to kit host identifiers."
  ([] (detect-host (System/getProperty "os.name") (System/getProperty "os.arch")))
  ([os-name os-arch]
   (let [os-l (str/lower-case (or os-name ""))
         arch-l (str/lower-case (or os-arch ""))
         os (cond
              (str/includes? os-l "linux") "linux"
              (or (str/includes? os-l "mac") (str/includes? os-l "darwin")) "darwin"
              (str/includes? os-l "win") "windows"
              :else os-l)
         arch (case arch-l
                ("amd64" "x86_64" "x64") "x86_64"
                ("aarch64" "arm64") "aarch64"
                arch-l)]
     (str os "-" arch))))

(defn valid-sha256?
  [s]
  (boolean (and (string? s)
                (= 64 (count s))
                (re-matches #"[0-9a-fA-F]{64}" s))))

(defn parse-app-edn
  "Safely parse app.edn using clojure.edn (never evaluates #=)."
  [text]
  (try
    (let [data (edn/read-string text)]
      (if (map? data)
        data
        (throw (ex-info "app.edn top-level form must be a map"
                        {:code :kit/invalid-manifest}))))
    (catch clojure.lang.ExceptionInfo e
      (throw e))
    (catch Exception e
      (throw (ex-info (str "Failed to parse app.edn: " (.getMessage e))
                      {:code :kit/invalid-manifest}
                      e)))))

(defn extract-manifest
  "Extract kit manifest map from either a Leiningen project map (:cosmo) or parsed app.edn."
  [project-or-edn]
  (if (contains? project-or-edn :cosmo)
    (let [c (:cosmo project-or-edn)]
      (cond-> c
        (and (not (:kit/version c)) (:kit-version c))
        (assoc :kit/version (:kit-version c))
        (and (not (:app/name c)) (:name project-or-edn))
        (assoc :app/name (:name project-or-edn))
        (and (not (:source-paths c)) (:source-paths project-or-edn))
        (assoc :source-paths (vec (:source-paths project-or-edn)))
        (and (not (:resource-paths c)) (:resource-paths project-or-edn))
        (assoc :resource-paths (vec (:resource-paths project-or-edn)))))
    project-or-edn))

(defn resolve-plan
  "Pure planner:
  Inputs:
    {:app-manifest  map (from project.clj :cosmo or app.edn)
     :release-meta  map (parsed kit-release.json) or nil
     :host          string e.g. \"linux-x86_64\"
     :cache-entries map of [kit-version host sha256] -> installed-path
     :mode          :prebuilt or :source
     :offline?      boolean}
  Returns:
    {:ok? true  :kit-version ... :host ... :artifact ... :actions [...]}
  or
    {:ok? false :errors [{:code ... :message ... :hint ...} ...]}"
  [{:keys [app-manifest release-meta host cache-entries mode offline?]}]
  (let [errors (transient [])
        err! (fn [code message & [extra]]
               (conj! errors (merge {:code code :message message} extra)))
        kit-ver (:kit/version app-manifest)
        valid-ver? (and (string? kit-ver) (not (str/blank? kit-ver)))]
    (when-not (map? app-manifest)
      (err! :kit/invalid-manifest "Manifest must be a map."))
    (when-not valid-ver?
      (err! :kit/missing-version
            ":kit/version must be a non-empty string in project.clj (:cosmo) or app.edn."
            {:hint "Add :cosmo {:kit/version \"0.4.4\" ...} to project.clj or :kit/version to app.edn."}))
    (when-not (#{:prebuilt :source} mode)
      (err! :kit/invalid-mode (str "Unsupported build mode: " mode)))

    (if (and (= mode :source) (zero? (count errors)))
      {:ok? true
       :mode :source
       :kit-version kit-ver
       :host host
       :actions [[:source/build {:kit-version kit-ver}]]}
      (do
        (if-not (map? release-meta)
          (err! :kit/missing-release-manifest
                "Release metadata (kit-release.json) is required in prebuilt mode."
                {:hint "Provide --release-manifest or ensure release metadata is reachable; use --source-build for an explicit source build."})
          (let [meta-ver (:kit_version release-meta)
                hosts (when (map? (:hosts release-meta))
                        (into {} (map (fn [[k v]] [(name k) v]) (:hosts release-meta))))
                host-entry (when hosts (get hosts host))]
            (when (and valid-ver? (not= meta-ver kit-ver))
              (err! :kit/version-mismatch
                    (str "Release manifest version " (pr-str meta-ver)
                         " does not match pinned :kit/version " (pr-str kit-ver) ".")
                    {:pinned kit-ver :manifest meta-ver}))
            (if-not (map? host-entry)
              (let [supported (vec (sort (keys (or hosts {}))))]
                (err! :kit/unsupported-host
                      (str "Host " host " is not supported by kit " (or kit-ver "?") ".")
                      {:host host
                       :supported supported
                       :hint (str "Supported hosts: "
                                  (if (seq supported) (str/join ", " supported) "none")
                                  ". Use a supported host or pass --source-build explicitly.")}))
              (let [url (:url host-entry)
                    sha (:sha256 host-entry)]
                (when-not (and (string? url) (not (str/blank? url)))
                  (err! :kit/invalid-release-manifest
                        (str "Release manifest entry for " host " is missing :url.")))
                (when-not (valid-sha256? sha)
                  (err! :kit/invalid-release-manifest
                        (str "Release manifest entry for " host " must have a 64-hex :sha256 digest.")))))))

        (let [errs (persistent! errors)]
          (if (seq errs)
            {:ok? false :errors errs}
            (let [hosts (into {} (map (fn [[k v]] [(name k) v]) (:hosts release-meta)))
                  host-entry (get hosts host)
                  sha (str/lower-case (:sha256 host-entry))
                  cached-path (get cache-entries [kit-ver host sha])
                  artifact {:kit-version kit-ver
                            :host host
                            :url (:url host-entry)
                            :sha256 sha
                            :abi (:abi host-entry)}]
              (cond
                cached-path
                {:ok? true
                 :mode :prebuilt
                 :kit-version kit-ver
                 :host host
                 :artifact artifact
                 :actions [[:cache/use {:path cached-path :sha256 sha}]
                           [:build/app {:kit-version kit-ver :host host :sha256 sha}]]}

                offline?
                {:ok? false
                 :errors [{:code :kit/offline-cache-miss
                           :message (str "Prebuilt kit " kit-ver " (" host ") is not in the local cache and --offline was specified.")
                           :hint "Run once while online to populate the cache, or pass --source-build explicitly."}]}

                :else
                {:ok? true
                 :mode :prebuilt
                 :kit-version kit-ver
                 :host host
                 :artifact artifact
                 :actions [[:artifact/download-and-install artifact]
                           [:build/app {:kit-version kit-ver :host host :sha256 sha}]]}))))))))
