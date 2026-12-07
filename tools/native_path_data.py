"""Image-checked applicability records for shared native defaults.

These are generated build inputs, never title addresses in engine code.
"""
import hashlib
import json
from pathlib import Path
from capstone import Cs, CS_ARCH_X86, CS_MODE_32


def cpu_absence(blob,image,functions,*,allow_queries=False):
    decoder=Cs(CS_ARCH_X86,CS_MODE_32)
    candidates=[];queries=[];unresolved=[]
    for section in image['sections']:
        if not section['flags'] & 4: continue
        data=blob[section['raw_offset']:section['raw_offset']+section['raw_size']]
        offset=0
        while True:
            offset=data.find(b'\x0f\xa2',offset)
            if offset<0: break
            pc=section['address']+offset
            owners=[f for f in functions if int(f['start'],16)<=pc<pc+2<=int(f['end'],16)]
            decoded=[]
            for function in owners:
                start,end=int(function['start'],16),int(function['end'],16)
                part=blob[section['raw_offset']+start-section['address']:section['raw_offset']+end-section['address']]
                for instruction in decoder.disasm(part,start):
                    if instruction.address<=pc<pc+2<=instruction.address+instruction.size:
                        if instruction.mnemonic=='cpuid':
                            if not allow_queries:raise ValueError('Capability query exists; supply its native body proof')
                            queries.append(hex(pc))
                        decoded.append(dict(function=function['start'],instruction=hex(instruction.address),
                            bytes=instruction.size,sha256=hashlib.sha256(instruction.bytes).hexdigest()))
            if not decoded:
                if owners:
                    if not allow_queries:raise ValueError('Undecoded CPUID candidate inside a discovered function')
                    unresolved.append(hex(pc))
                decoded.append(dict(outside_function_inventory=True,
                    surrounding_sha256=hashlib.sha256(data[max(0,offset-16):offset+18]).hexdigest()))
            candidates.append(dict(address=hex(pc),owners=decoded))
            offset+=2
    result=dict(xbe_sha256=image['sha256'],raw_cpuid_candidates=candidates,query_instructions=len(queries),
        scope='Discovered original functions; undiscovered code retains the counted interpreter and configured CPUID')
    if allow_queries:result.update(query_addresses=queries,unresolved_candidates=unresolved)
    return result


def fallback_contract(blob,image,functions):
    from capstone.x86 import X86_OP_IMM
    decoder=Cs(CS_ARCH_X86,CS_MODE_32);decoder.detail=True
    records=[]
    for function in functions:
        start,end=int(function['start'],16),int(function['end'],16)
        section=next((s for s in image['sections'] if s['address']<=start<end<=s['address']+s['raw_size']),None)
        if not section:continue
        offset=section['raw_offset']+start-section['address'];data=blob[offset:offset+end-start]
        instructions=list(decoder.disasm(data,start))
        for index,branch in enumerate(instructions):
            if (not index or not branch.mnemonic.startswith('j') or branch.mnemonic=='jmp' or
                not branch.operands or branch.operands[0].type!=X86_OP_IMM):continue
            compare=instructions[index-1]
            if compare.mnemonic not in ('cmp','test') or branch.operands[0].imm!=compare.address:continue
            pc,stop=compare.address,branch.address+branch.size
            records.append(dict(function=function['start'],start=hex(pc),end=hex(stop),
                sha256=hashlib.sha256(data[pc-start:stop-start]).hexdigest()))
    return dict(version=2,xbe_sha256=image['sha256'],loops=[],fallbacks=records,
        reason='No reviewed callback publisher for these two-instruction poll shapes; retain and count original branches.')


def refresh(xbe,output,contract=None):
    from aot_inventory import parse_xbe
    from native_poll_waits import apply
    output=Path(output);blob=Path(xbe).read_bytes();image=parse_xbe(blob)
    manifest_path=output/'generation.aot-private.json'
    manifest=json.loads(manifest_path.read_text())
    if manifest['sha256']!=image['sha256']:raise ValueError('Native paths belong to another image')
    if contract is None:
        contract=fallback_contract(blob,image,json.loads((output/'disasm/functions.json').read_text()))
    manifest['poll_waits']=apply(blob,image,output/'gen',contract)
    absent=bool(manifest.get('cpu_binding',{}).get('not_applicable'))
    poll=manifest['poll_waits']
    header=('/* Image-derived applicability; shared implementations stay in the engine. */\n'
        f'#define PILOT_CPU_QUERY_ABSENT {int(absent)}\n'
        f'#define PILOT_NATIVE_POLL_UNITS {len(poll["native_units"])}u\n'
        f'#define PILOT_UNKNOWN_POLL_SHAPES {len(contract.get("fallbacks",contract.get("deferred_loops",[])))}u\n')
    path=output/'gen/pilot_native_paths.h'
    if not path.exists() or path.read_text()!=header:path.write_text(header,encoding='utf-8',newline='\n')
    manifest['files']={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted((output/'gen').iterdir()) if p.is_file()}
    manifest_path.write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    return manifest
