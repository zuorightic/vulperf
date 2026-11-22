ThisBuild / scalaVersion := "2.13.18"
ThisBuild / organization := "tcnewlab"
ThisBuild / version := "0.1.0-SNAPSHOT"

val chiselVersion = "7.15.0"

lazy val root = (project in file("."))
  .settings(
    name := "rv64-chisel",
    libraryDependencies += "org.chipsalliance" %% "chisel" % chiselVersion,
    libraryDependencies += "org.scalatest" %% "scalatest" % "3.2.19" % Test,
    addCompilerPlugin("org.chipsalliance" % "chisel-plugin" % chiselVersion cross CrossVersion.full),
    scalacOptions ++= Seq("-deprecation", "-feature", "-unchecked", "-Xcheckinit"),
    Compile / run / fork := true
  )
