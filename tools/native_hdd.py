"""Declarative, read-only FATX title-content import through the shared driver.

An HDD image supplies content only. This never mounts it as writable native
save storage or asks the player for individually extracted retail assets.
"""
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import tempfile

SCHEMA='xboxllr.hdd-content-import.v1'
EXTENSIONS=('.img','.raw','.bin','.qcow2')


def _name(value):
    from native_disc import safe_name
    if not isinstance(value,str) or not value or len(value)>42:
        raise ValueError('Invalid original FATX content name')
    try:return safe_name(value.encode('ascii'))
    except UnicodeError:raise ValueError('Unsupported original FATX content name') from None


def policy(data):
    source=data.get('content',{}).get('source')
    if source is None:return None
    if not isinstance(source,dict) or source.get('kind')!='fatx':raise ValueError('Unsupported content source')
    if set(source)-{'kind','partition','include','required_directories'}:raise ValueError('Unknown content source option')
    partition=source.get('partition')
    if type(partition) is not int or not 1<=partition<=5:raise ValueError('Invalid content partition')
    image=data['content'].get('image','default.xbe')
    _name(image)
    include=source.get('include',[image]);required=source.get('required_directories',[])
    for values in (include,required):
        if isinstance(values,list) and any(not isinstance(name,str) or len(name)>42 for name in values):
            raise ValueError('Invalid original FATX content name')
        if not isinstance(values,list) or not values or len(values)>64 or len(set(n.casefold() for n in values))!=len(values):
            if values==[]:continue
            raise ValueError('Invalid original content include list')
        for name in values:_name(name)
    if image.casefold() not in {name.casefold() for name in include} or not {n.casefold() for n in required}<={n.casefold() for n in include}:
        raise ValueError('Required content must be declared in the include list')
    return dict(partition=partition,image=image,include=include,required_directories=required)


def is_hdd(data,image):
    return policy(data) is not None and Path(image).suffix.lower() in EXTENSIONS


def _source_identity(image,storage):
    info=image.stat()
    return dict(path=str(image),bytes=info.st_size,mtime_ns=info.st_mtime_ns,
                volume=storage.identity())


def _xbe(storage,configuration):
    rows=storage.entries(configuration['partition'])
    matches=[row for row in rows if row['name'].casefold()==configuration['image'].casefold() and not row['directory']]
    if len(matches)!=1 or not 0x178<=matches[0]['size']<=8*1024*1024:
        raise ValueError('The original HDD image has no supported executable')
    row=matches[0]
    return b''.join(storage.read(configuration['partition'],row['name'],offset,min(4*1024*1024,row['size']-offset))
                    for offset in range(0,row['size'],4*1024*1024))


def image_digest(data,image,library):
    from native_storage import StorageReader
    configuration=policy(data)
    with StorageReader(library,image) as storage:
        return hashlib.sha256(_xbe(storage,configuration)).hexdigest()


def prepare_game(root,data,image,library,progress=None,*,cached_only=False):
    from native_storage import StorageReader
    from native_revisions import select
    from native_release_runtime import inside,session_lock
    from native_disc import ordinary,remove_partial,SCHEMA as OWNER_SCHEMA
    image=Path(image).resolve(strict=True);configuration=policy(data)
    with StorageReader(library,image) as storage, ExitStack() as leases:
        identity=_source_identity(image,storage)
        digest=hashlib.sha256(_xbe(storage,configuration)).hexdigest()
        select(data.get('_catalog',data),digest)
        store=inside(Path(root),'data/discs');store.mkdir(parents=True,exist_ok=True)
        leases.enter_context(session_lock(store))
        key=hashlib.sha256(json.dumps([identity,digest,configuration],sort_keys=True).encode()).hexdigest()
        destination=inside(Path(root),'data/discs/'+key)
        if destination.exists():
            ordinary(destination);receipt=destination/'import.json';ordinary(receipt)
            if receipt.stat().st_size>32*1024*1024:raise ValueError('HDD content metadata is invalid')
            record=json.loads(receipt.read_text(encoding='utf-8'))
            if record.get('schema')!=SCHEMA or record.get('source')!=identity or record.get('xbe_sha256')!=digest:
                raise ValueError('HDD content cache identity changed; existing data was preserved')
            content=inside(destination,'files');ordinary(content)
            for name in record.get('directories',[]):
                if progress is not None: progress.check()
                path=inside(content,name);ordinary(path)
                if not path.is_dir():raise ValueError('Imported original directories are incomplete')
            for name,size in record.get('files',{}).items():
                if progress is not None: progress.check()
                path=inside(content,name);ordinary(path)
                if not path.is_file() or path.stat().st_size!=size:raise ValueError('Imported original files are incomplete')
            executable=inside(content,record['image'])
            if hashlib.sha256(executable.read_bytes()).hexdigest()!=digest:raise ValueError('Imported executable changed')
            return executable
        if cached_only:
            raise ValueError('Game files are not ready. Select the image again to prepare them.')
        if progress is None:
            from native_disc_progress import Progress
            progress=Progress(data['title'].get('name','Xbox title'))
        with progress:
            rows=storage.entries(configuration['partition'])
            by_name={row['name'].casefold():row for row in rows}
            if len(by_name)!=len(rows):raise ValueError('Duplicate original HDD names')
            for name in configuration['required_directories']:
                if name.casefold() not in by_name or not by_name[name.casefold()]['directory']:
                    raise ValueError('Required original title files are missing from the HDD image')
            files={};directories=[]
            def enumerate_file(row,parent='',depth=0):
                progress.check()
                if depth>64 or len(files)+len(directories)>=65536:raise ValueError('Original content tree exceeds the import bounds')
                _name(row['name']);name=(parent+'/' if parent else '')+row['name']
                if row['directory']:
                    directories.append(name)
                    children=storage.entries(configuration['partition'],name)
                    if len({child['name'].casefold() for child in children})!=len(children):raise ValueError('Duplicate original HDD names')
                    for child in children:enumerate_file(child,name,depth+1)
                else:files[name]=row['size']
            for name in configuration['include']:
                row=by_name.get(name.casefold())
                if row is not None:enumerate_file(row)
            total=sum(files.values())
            if total>16*1024**3 or shutil.disk_usage(store).free<total+64*1024*1024:
                raise ValueError('There is not enough space to import the original title files')
            candidate=Path(tempfile.mkdtemp(prefix='.import-',dir=store))
            (candidate/'.import-owner.json').write_text(json.dumps(dict(schema=OWNER_SCHEMA)))
            content=candidate/'files';content.mkdir();done=0
            try:
                for name in directories:inside(content,name).mkdir(parents=True,exist_ok=True)
                for name,size in files.items():
                    target=inside(content,name);target.parent.mkdir(parents=True,exist_ok=True)
                    with target.open('xb') as output:
                        for offset in range(0,size,4*1024*1024):
                            progress.check();chunk=storage.read(configuration['partition'],name,offset,min(4*1024*1024,size-offset))
                            output.write(chunk);done+=len(chunk);progress.update(done,total,name)
                executable=next(name for name in files if name.casefold()==configuration['image'].casefold())
                if _source_identity(image,storage)!=identity or hashlib.sha256((content/executable).read_bytes()).hexdigest()!=digest:
                    raise ValueError('Original image changed during import')
                record=dict(schema=SCHEMA,source=identity,xbe_sha256=digest,image=executable,files=files,directories=directories)
                with (candidate/'import.json').open('x',encoding='utf-8') as out:
                    json.dump(record,out,sort_keys=True);out.flush();os.fsync(out.fileno())
                progress.check()
                candidate.rename(destination)
                return destination/'files'/executable
            finally:
                if candidate.exists():remove_partial(candidate,store)
