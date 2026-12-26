(ns leiningen.cosmo.ui-facade
  "Kit-owned UI facade gate (replaces scripts/check-ui-facade.sh).
  Ensures form/consequence mismatch stays unrepresentable in every app."
  (:require [clojure.java.io :as io]
            [clojure.string :as str])
  (:import [java.io File]))

(defn- read-lines-if-exists [^File f]
  (if (.isFile f)
    (->> (str/split-lines (slurp f))
         (map str/trim)
         (remove str/blank?)
         set)
    #{}))

(defn- jank-files [^File dir]
  (if-not (.isDirectory dir)
    []
    (->> (file-seq dir)
         (filter #(and (.isFile ^File %) (str/ends-with? (.getName ^File %) ".jank")))
         (sort-by #(.getPath ^File %)))))

(defn- rel-path [^File root ^File f]
  (str (.relativize (.toPath (.getCanonicalFile root))
                    (.toPath (.getCanonicalFile f)))))

(defn- grep-file [^File root ^File f regex]
  (let [rel (rel-path root f)]
    (keep-indexed
      (fn [idx line]
        (when (re-find regex line)
          {:file rel :line (inc idx) :text line}))
      (str/split-lines (slurp f)))))

(def ^:private allowed-pane-ui-re
  #"ui\.(theme|text|separator|progress|push|pop|begin_child|end_child|channels)")

(defn check-dir
  "Run all UI facade checks on app-root / src-rel.
  Returns {:ok? bool :violations [{:rule kw :file str :line int :text str} ...]}."
  ([^File app-root] (check-dir app-root "src"))
  ([^File app-root src-rel]
   (let [src-dir (io/file app-root src-rel)
         allow (read-lines-if-exists (io/file app-root ".ui-facade-allow"))
         panes (read-lines-if-exists (io/file app-root ".ui-facade-panes"))
         files (jank-files src-dir)
         v1 (for [f files
                  hit (grep-file app-root f #"tab_item_button|TabItemButton")]
              (assoc hit :rule :tab-item-button-banned))
         v2 (for [f files
                  hit (grep-file app-root f #"begin-tab-item|begin_tab_item|with-tab-item|with-tab-bar|begin-tab-bar|begin_tab_bar")
                  :when (not (contains? allow (:file hit)))]
              (assoc hit :rule :raw-tab-outside-allowlist))
         v3 (for [f files
                  hit (grep-file app-root f #":kind :(mode|action|toggle|selection|text-input|bounded-numeric|disclosure|display)\b")]
              (assoc hit :rule :raw-descriptor-literal))
         v4 (for [pane-rel (sort panes)
                  :let [pf (io/file app-root pane-rel)]
                  :when (.isFile pf)
                  hit (grep-file app-root pf #"\bui\.[a-z_]+")
                  :when (not (re-find allowed-pane-ui-re (:text hit)))]
              (assoc hit :rule :raw-widget-in-pane))
         violations (vec (concat v1 v2 v3 v4))]
     {:ok? (empty? violations)
      :violations violations})))
