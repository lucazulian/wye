# Web servers.
terraform {
  required_version = ">= 1.5"
}

variable "region" {
  type    = string
  default = "eu-west-1"
}

locals {
  name = "web-${var.region}"
  tags = { for k, v in var.tags : k => upper(v) }
}

resource "aws_instance" "web" {
  count         = 2
  ami           = data.aws_ami.ubuntu.id
  instance_type = "t3.micro"
  tags          = local.tags

  lifecycle {
    create_before_destroy = true
  }
}

output "ids" {
  value = aws_instance.web[*].id
}
