#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
#
# Precompiles libcamera's IPC templates into the zip that `generate.py
# generate --bytecode_path` loads, as `generate.py precompile` does
# (template_expander.PrecompileTemplates), but from the templates' own
# directory: in a Soong host tool, the generator module is inside a zip,
# where Jinja's file system loader can't read the templates next to it.
#
# Usage: precompile_templates.py OUTPUT_ZIP TEMPLATE_DIR

import sys

import jinja2

from generators import mojom_libcamera_generator


def main(argv):
    if len(argv) != 3:
        print(f'Usage: {argv[0]} output_zip template_dir', file=sys.stderr)
        return 1

    generator = mojom_libcamera_generator.Generator(None)
    env = jinja2.Environment(loader=jinja2.FileSystemLoader([argv[2]]))
    env.filters.update(generator.GetFilters())
    env.compile_templates(argv[1], extensions=['tmpl'], zip='stored',
                          ignore_errors=False)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
