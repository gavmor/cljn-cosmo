(defproject org.cljn-cosmo/cljn-cosmo "0.4.12"
  :description "ClojureNative (jank) -> Cosmopolitan APE kit"
  :url "https://github.com/gavmor/cljn-cosmo"
  :license {:name "MPL-2.0"
            :url "https://www.mozilla.org/en-US/MPL/2.0/"}
  :source-paths ["src" "examples"]
  :test-paths ["test"]
  :plugins [[org.jank-lang/lein-jank "2026.11-1"]
            [org.cljn-cosmo/lein-cosmo "0.4.12"]]
  :middleware [leiningen.jank/middleware]
  :main portable-app.core
  :cosmo {:kit/version "0.4.12"
          :source-paths ["examples"]
          :binaries [{:name "portable-app"
                      :kind :console
                      :entry portable-app.core}
                     {:name "jank-implot"
                      :kind :gui
                      :entry app.core
                      :capabilities #{:ui/core :ui/plots :ui/nodes}}]}
  :profiles {:debug {:target-dir "target/debug"
                     :jank {:optimization-level 0}}
             :release {:target-dir "target/release"
                       :jank {:optimization-level 3}}})
