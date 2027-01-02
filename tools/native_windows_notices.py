"""Notice attribution for declared Windows player and embedded-Python inputs.

No original-byte scan. Unknown runtime DLLs fail before a package is accepted.
"""
from pathlib import Path
import hashlib,json,re

ROOT=Path(__file__).resolve().parents[1]
LIBRARIES={'libgcc_s_seh-1.dll':'gcc-runtime','libstdc++-6.dll':'gcc-runtime',
    'libwinpthread-1.dll':'winpthreads','sdl2.dll':'SDL2',
    'msvcp140.dll':'Microsoft-VC-Runtime','msvcp140_atomic_wait.dll':'Microsoft-VC-Runtime',
    'vcruntime140.dll':'Microsoft-VC-Runtime','vcruntime140_1.dll':'Microsoft-VC-Runtime'}
PROJECT_LIBRARIES={'xboxllr_storage.dll','libxboxllr_storage.dll'}
PYTHON_LIBRARIES={'libcrypto-3.dll':'OpenSSL','libssl-3.dll':'OpenSSL',
    'libffi-8.dll':'libffi','sqlite3.dll':'SQLite',
    'vcruntime140.dll':'Microsoft-VC-Runtime','vcruntime140_1.dll':'Microsoft-VC-Runtime'}

def sha(path):
    with Path(path).open('rb') as stream:return hashlib.file_digest(stream,'sha256').hexdigest()

def llvm_mingw(metadata):
    """Match the reviewed MinGW runtime, excluding clang-cl and GNU libstdc++."""
    for c_path in metadata:
        for lang in ('C', 'CXX'):
            path = c_path.with_name(f'CMake{lang}Compiler.cmake')
            if not path.is_file():
                return False
            fields = dict(re.findall(r'set\(CMAKE_' + lang + r'_(\w+) "([^"]*)"\)', path.read_text()))
            if (fields.get('COMPILER_ID') != 'Clang' or fields.get('PLATFORM_ID') != 'MinGW'
                    or fields.get('COMPILER_VERSION') != '22.1.8'):
                return False
            if lang == 'CXX':
                libs = set(fields.get('IMPLICIT_LINK_LIBRARIES', '').split(';'))
                if not {'c++', 'unwind', 'mingw32'} <= libs or 'stdc++' in libs:
                    return False
    return bool(metadata)

def collect(output,native,python,*,embed,cache,project_files):
    output=Path(output).resolve(strict=True);registry=json.loads((ROOT/'LICENSES/windows/SOURCES.json').read_text())
    if sha(embed)!=registry['python_embed_sha256']:
        raise ValueError('Use the declared official embedded Python input or add its reviewed notice provenance')
    metadata=list(Path(cache).parent.glob('CMakeFiles/*/CMakeCCompiler.cmake'))
    compilers={match.group(1) for path in metadata
        if (match:=re.search(r'set\(CMAKE_C_COMPILER_ID \"([^\"]+)\"\)',path.read_text()))}
    if compilers=={'GNU'}:static=['MinGW-w64-runtime','gcc-runtime','winpthreads']
    elif compilers=={'Clang'} and llvm_mingw(metadata):static=['MinGW-w64-runtime','LLVM-MinGW','winpthreads']
    elif compilers=={'MSVC'}:static=['Microsoft-VC-Runtime']
    else:raise ValueError('Unknown compiled Windows runtime provider: '+str(sorted(compilers)))
    project={Path(path).resolve() for path in project_files};used=set(static);files=[]
    for namespace,report in [('native',native),('python',python)]:
        if not report['complete']:raise ValueError('Incomplete '+namespace+' dependency closure')
        for row in report['files']:
            path=Path(row['source']).resolve();name=path.name.lower()
            if namespace=='python':
                provider=PYTHON_LIBRARIES.get(name,'CPython')
            elif path in project or name in PROJECT_LIBRARIES:provider='project'
            else:
                provider=LIBRARIES.get(name)
                if provider is None:raise ValueError('Unattributed Windows runtime: '+path.name)
            if provider!='project':used.add(provider)
            files.append({'file':path.relative_to(output).as_posix(),'sha256':row['sha256'],'provider':provider})
    providers={}
    for provider in sorted(used):
        row=registry['providers'][provider];notices=[]
        for name in row['files']:
            relative=name[1:] if name.startswith('@') else 'notices/LICENSES/windows/'+name
            path=(output/relative).resolve()
            if not path.is_relative_to(output.resolve()) or not path.is_file():
                raise ValueError('Missing runtime notice: '+provider+' '+name)
            digest=sha(path)
            if not name.startswith('@') and digest!=registry['notice_sha256'][name]:
                raise ValueError('Runtime notice changed: '+provider+' '+name)
            notices.append({'file':path.relative_to(output).as_posix(),'sha256':digest})
        providers[provider]={'source':row,'notices':notices}
    record={'schema':'xboxllr.windows-notices.v1','complete':True,
        'static_runtime_providers':static,'static_runtime_scope':'native-player-build',
        'providers':providers,'files':files}
    (output/'notices/WINDOWS-RUNTIMES.json').write_text(json.dumps(record,indent=2)+'\n',encoding='utf-8')
    return record
