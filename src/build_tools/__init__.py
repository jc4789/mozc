# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0

"""組む時の Python の道具。辞書と表の生成器（gen_*.py）が使う。

Bazel の組みは消したが、この三つの module（code_generator_util・mozc_version・
serialized_string_array_builder）は **データの生成器が実際に import する** ので残す。
Bazel の .bzl と、他の OS のためだけの道具（codesign_mac.py・build_qt.py など）は残さない。
"""
