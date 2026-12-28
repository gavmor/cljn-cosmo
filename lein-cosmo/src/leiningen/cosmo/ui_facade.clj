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
         (remove #(or (str/blank? %) (str/starts-with? % "#")))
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

(defn strip-comments-and-strings
  "Blanks Clojure/jank string literals and `;` line comments to spaces while
   preserving line numbers, so docstrings/comments mentioning banned forms
   (e.g. \"zero (for ...) bloat\") never trigger false positives."
  [^String src]
  (let [n  (.length src)
        sb (StringBuilder. n)]
    (loop [i 0, in-str? false, in-comment? false]
      (if (>= i n)
        (.toString sb)
        (let [c (.charAt src i)]
          (cond
            in-comment?
            (if (= c \newline)
              (do (.append sb \newline) (recur (inc i) false false))
              (do (.append sb \space)   (recur (inc i) false true)))

            in-str?
            (cond
              (and (= c \\) (< (inc i) n))
              (let [nxt (.charAt src (inc i))]
                (.append sb \space)
                (.append sb (if (= nxt \newline) \newline \space))
                (recur (+ i 2) true false))

              (= c \")
              (do (.append sb \space) (recur (inc i) false false))

              (= c \newline)
              (do (.append sb \newline) (recur (inc i) true false))

              :else
              (do (.append sb \space) (recur (inc i) true false)))

            (= c \;)
            (do (.append sb \space) (recur (inc i) false true))

            (= c \")
            (do (.append sb \space) (recur (inc i) true false))

            :else
            (do (.append sb c) (recur (inc i) false false))))))))

(defn- grep-lines [rel raw-lines sanitized-lines regex]
  (keep-indexed
    (fn [idx sanitized-line]
      (when (re-find regex sanitized-line)
        {:file rel :line (inc idx) :text (nth raw-lines idx "")}))
    sanitized-lines))

(defn- read-split [^File f]
  (let [raw (slurp f)]
    {:raw       (str/split-lines raw)
     :sanitized (str/split-lines (strip-comments-and-strings raw))}))

(def ^:private allowed-pane-ui-re
  #"ui\.(theme|text|separator|progress|push|pop|begin_child|end_child|channels)")

(def ^:private view-rules
  [[:native-interop-in-view
    #"(\(:include\b|\(:refer-global\b|\bcpp/|\bkit\.ui-components\b)"]
   [:raw-ui-in-view
    #"\bui\.[a-z_]+"]
   [:bloat-macro-in-view
    #"\(\s*(case|for|doseq)\b"]
   [:cmd-closure-in-view
    #":(cmd|on-change)\s+(\(fn\b|#\()"]])

(defn check-dir
  "Run all UI facade checks on app-root / src-rel.
   Stratified boundary enforcement:
     - Global (all src/**/*.jank): no TabItemButton, no raw tabs outside
       `.ui-facade-allow`, no raw descriptor literals.
     - Path 2 (`.ui-facade-panes`): allows layout/text `ui.*` helpers while
       banning raw interactive widgets.
     - Path 1 (`.ui-facade-views`, opt-in): strict pure Hiccup + `kit.ui-facade`
       views — zero C++ includes/interop, zero `ui.*`, zero `case`/`for`/`doseq`,
       and zero inline `:cmd`/`:on-change` closures.
   Returns {:ok? bool :violations [{:rule kw :file str :line int :text str} ...]}."
  ([^File app-root] (check-dir app-root "src"))
  ([^File app-root src-rel]
   (let [src-dir (io/file app-root src-rel)
         allow   (read-lines-if-exists (io/file app-root ".ui-facade-allow"))
         panes   (read-lines-if-exists (io/file app-root ".ui-facade-panes"))
         views   (read-lines-if-exists (io/file app-root ".ui-facade-views"))
         files   (jank-files src-dir)
         parsed  (into {} (map (fn [f] [(rel-path app-root f) (read-split f)]) files))
         v1 (for [[rel {:keys [raw sanitized]}] parsed
                  hit (grep-lines rel raw sanitized #"tab_item_button|TabItemButton")]
              (assoc hit :rule :tab-item-button-banned))
         v2 (for [[rel {:keys [raw sanitized]}] parsed
                  :when (not (contains? allow rel))
                  hit (grep-lines rel raw sanitized #"begin-tab-item|begin_tab_item|with-tab-item|with-tab-bar|begin-tab-bar|begin_tab_bar")]
              (assoc hit :rule :raw-tab-outside-allowlist))
         v3 (for [[rel {:keys [raw sanitized]}] parsed
                  hit (grep-lines rel raw sanitized #":kind\s+:(mode|action|toggle|selection|text-input|bounded-numeric|disclosure|display)\b")]
              (assoc hit :rule :raw-descriptor-literal))
         v4 (for [pane-rel (sort panes)
                  :let [pf (io/file app-root pane-rel)]
                  :when (.isFile pf)
                  :let [{:keys [raw sanitized]} (or (get parsed pane-rel) (read-split pf))]
                  hit (grep-lines pane-rel raw sanitized #"\bui\.[a-z_]+")
                  :when (not (re-find allowed-pane-ui-re (nth sanitized (dec (:line hit)) "")))]
              (assoc hit :rule :raw-widget-in-pane))
         v5 (for [view-rel (sort views)
                  :let [vf (io/file app-root view-rel)]
                  :when (.isFile vf)
                  :let [{:keys [raw sanitized]} (or (get parsed view-rel) (read-split vf))]
                  [rule regex] view-rules
                  hit (grep-lines view-rel raw sanitized regex)]
              (assoc hit :rule rule))
         violations (vec (concat v1 v2 v3 v4 v5))]
     {:ok? (empty? violations)
      :violations violations})))
