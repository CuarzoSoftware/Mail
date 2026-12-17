project(
    'cz-mail',
    'c', 'cpp',
    version : '0.1.0',
    meson_version: '>= 0.60.0',
    default_options: [
        'warning_level=2',
        'cpp_std=c++20',
    ]
)

# Installed, or built with it in the Cuarzo tree (subprojects/cz-mail)
cz_core_dep     = dependency('cz-core', fallback : ['cz-core', 'cz_core_dep'])
cz_taskd_dep    = dependency('cz-taskd', fallback : ['cz-taskd', 'cz_taskd_dep'])
cz_services_dep = dependency('cz-services', fallback : ['cz-services', 'cz_services_dep'])

# -------------- MODEL --------------

# The messages, and how they're stored: shared by the app and its task (so built position independent)
model = static_library(
    'cz-mail-model',
    sources : run_command('find', './src/Model', '-type', 'f', '-name', '*.cpp', check : false).stdout().strip().split('\n'),
    include_directories : ['./src'],
    dependencies : [cz_core_dep],
    pic : true,
    install : false)

model_dep = declare_dependency(
    include_directories : ['./src'],
    dependencies : [cz_core_dep],
    link_with : model)

# -------------- TASK --------------

# Receives and sends mail, even while the app isn't running: loaded by cz-taskd from its tasks directory
tasks_dir = cz_taskd_dep.get_variable(pkgconfig : 'tasksdir', internal : 'tasksdir')
cpp = meson.get_compiler('cpp')
systemd_dep = dependency(['libsystemd', 'libelogind', 'basu']) # The task asks Crystals for the sent sound

shared_module(
    'cz-mail-task',
    sources : ['src/Task/MailTask.cpp', 'src/Task/Worker.cpp'],
    include_directories : ['./src'],
    cpp_args : cpp.get_supported_arguments('-fno-gnu-unique'), # So cz-taskd can unload it (and load it again updated)
    dependencies : [model_dep, cz_core_dep, cz_taskd_dep, cz_services_dep, systemd_dep],
    name_prefix : '',
    install : true,
    install_dir : tasks_dir)

# -------------- APP --------------

if get_option('app')
    cz_skia_dep   = dependency('cz-skia', fallback : ['cz-skia', 'cz_skia_dep'], include_type : 'system')
    cz_ream_dep   = dependency('cz-ream', fallback : ['cz-ream', 'cz_ream_dep'])
    cz_kay_dep    = dependency('cz-kay', fallback : ['cz-kay', 'cz_kay_dep'])
    cz_marco_dep  = dependency('cz-marco', fallback : ['cz-marco', 'cz_marco_dep'])
    cz_heaven_dep = dependency('cz-heaven-client', fallback : ['cz-heaven', 'cz_heaven_client_dep'])

    # Messages in HTML (see third_party/README.md)
    litehtml = static_library(
        'cz-mail-litehtml',
        sources : run_command('find', './third_party/litehtml/src', '-type', 'f', '(', '-name', '*.cpp', '-o', '-name', '*.c', ')', check : false).stdout().strip().split('\n'),
        include_directories : ['./third_party/litehtml/include', './third_party/litehtml/include/litehtml', './third_party/litehtml/src/gumbo/include', './third_party/litehtml/src/gumbo/include/gumbo'],
        cpp_args : ['-w'],
        c_args : ['-w'],
        install : false)

    litehtml_dep = declare_dependency(
        include_directories : include_directories('./third_party/litehtml/include', is_system : true),
        link_with : litehtml)

    executable(
        'cz-mail',
        cpp_args : ['-DAPP_VERSION="' + meson.project_version() + '"'],
        sources : run_command('find', './src/App', '-type', 'f', '-name', '*.cpp', check : false).stdout().strip().split('\n'),
        include_directories : ['./src'],
        dependencies : [
            model_dep,
            litehtml_dep,
            cz_core_dep,
            cz_skia_dep,
            cz_ream_dep,
            cz_kay_dep,
            cz_marco_dep,
            cz_heaven_dep,
            cz_services_dep,
            systemd_dep,
        ],
        install : true)

    install_data('data/org.cuarzo.Mail.desktop',
        install_dir : get_option('datadir') / 'applications')
endif

# -------------- TESTS --------------

test('model', executable('cz-mail-model-tests', 'tests/model-tests.cpp', dependencies : [model_dep], install : false))
