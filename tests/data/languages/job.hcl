# A job for Nomad.
job "web" {
  datacenters = ["dc1"]
  type        = "service"

  group "app" {
    count = 2

    task "server" {
      driver = "docker"
      config {
        image = "nginx:${version}"
        ports = ["http"]
      }
      env = {
        DEBUG = true
        LEVEL = null
      }
    }
  }
}
