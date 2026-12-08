project(
  'fcitx5-smart-phrase-addon',
  'cpp',
  version: '0.1.0',
  license: 'LGPL-2.1-or-later',
  default_options: [
    'buildtype=release',
    'cpp_std=c++23',
    'warning_level=2',
  ],
)

fcitx_core = dependency('Fcitx5Core', version: '>=5.1.22')
fcitx_config = dependency('Fcitx5Config')
fcitx_utils = dependency('Fcitx5Utils')
libime_pinyin = dependency('LibIMEPinyin', version: '>=1.1.14', method: 'cmake')

smartphrase = shared_module(
  'smartphrase',
  files(
    'src/smartphrase.cpp',
    'src/smartphraseaddon.cpp',
  ),
  name_prefix: '',
  dependencies: [
    fcitx_core,
    fcitx_config,
    fcitx_utils,
    libime_pinyin,
  ],
  install: true,
  install_dir: get_option('libdir') / 'fcitx5',
)

install_data(
  'smartphrase.conf',
  install_dir: get_option('datadir') / 'fcitx5' / 'addon',
)
