(ns leiningen.cosmo.doctor
  "Pre-flight host dependency checks with actionable diagnostics."
  (:require [clojure.java.io :as io]
            [clojure.java.shell :as sh]
            [clojure.string :as str]
            [leiningen.cosmo.plan :as plan]))

(defn- which [cmd]
  (let [{:keys [exit out]} (sh/sh "which" cmd)]
    (when (zero? exit)
      (str/trim out))))

(defn check-host
  "Check required host tools. Returns {:ok? bool :host str :checks [...]}."
  ([] (check-host {}))
  ([{:keys [source-build? which-fn]
     :or {which-fn which}}]
   (let [host (plan/detect-host)
         required (cond-> [{:name "tar" :hint "Install GNU tar (apt install tar / brew install gnu-tar)."}
                           {:name "g++" :hint "Install GCC 14 + libstdc++-14-dev (apt install g++-14 libstdc++-14-dev)."}
                           {:name "curl" :hint "Install curl (apt install curl)."}]
                    source-build?
                    (into [{:name "git" :hint "Install git (apt install git)."}
                           {:name "cmake" :hint "Install CMake >= 3.28 (mise install)."}
                           {:name "cosmoc++" :hint "Install cosmocc 5.1.0 (mise install)."}]))
         checks (mapv (fn [{:keys [name hint]}]
                        (let [p (which-fn name)]
                          {:tool name
                           :ok? (boolean p)
                           :path p
                           :hint (when-not p hint)}))
                      required)]
     {:ok? (every? :ok? checks)
      :host host
      :checks checks})))
