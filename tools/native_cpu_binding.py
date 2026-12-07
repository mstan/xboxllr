#!/usr/bin/env python3
"""Bind the inspected cdecl MMX capability query, preserving its original body."""
import argparse
import json
import hashlib
from pathlib import Path
from native_binding import Binding

def bind(xbe,output,symbols,profile=None):
    context=Binding(xbe,output,symbols)
    from native_binding import has_profile_binding
    if has_profile_binding(context.image['sha256'],'cpu',profile):
        proof=context.require_profile('cpu',profile,adapter=('x86-mmx-cdecl-v1','x86-capability-absent-v1'))
    else:
        from native_path_data import cpu_absence
        evidence=cpu_absence(context.blob,context.image,context.functions,allow_queries=True)
        if evidence['query_instructions'] or evidence['unresolved_candidates']:
            # An optional whole-query replacement may decline. Keep the
            # original compiled body and its counted instruction-level CPUID
            # service instead of making a new title fail generation.
            binding=dict(xbe_sha256=context.image['sha256'],declined=True,not_applicable=False,
                reason='No reviewed whole-query body; original code and counted CPUID service retained.',
                evidence=evidence)
            path=context.generated/'pilot_cpu_original.json'
            path.write_text(json.dumps(binding,indent=2)+'\n',encoding='utf-8')
            (output/'cpu-binding.aot-private.json').write_text(json.dumps(binding,indent=2)+'\n',encoding='utf-8')
            context.manifest['cpu_binding']=binding
            context.manifest['files'][path.name]=hashlib.sha256(path.read_bytes()).hexdigest()
            context.manifest_path.write_text(json.dumps(context.manifest,indent=2)+'\n',encoding='utf-8')
            return binding
        proof=dict(adapter='x86-capability-absent-v1',
                   evidence=cpu_absence(context.blob,context.image,context.functions))
    if proof['adapter']=='x86-capability-absent-v1':
        from native_path_data import cpu_absence
        evidence=cpu_absence(context.blob,context.image,context.functions)
        if evidence != proof['evidence']:
            raise ValueError('CPU capability absence evidence changed')
        binding=dict(xbe_sha256=context.image['sha256'],not_applicable=True,
                     reason='No capability query in the discovered instruction inventory; unknown code retains the configured CPUID interpreter.',evidence=evidence)
        path=context.generated/'pilot_cpu_absent.json'
        path.write_text(json.dumps(binding,indent=2)+'\n',encoding='utf-8')
        (output/'cpu-binding.aot-private.json').write_text(json.dumps(binding,indent=2)+'\n',encoding='utf-8')
        context.manifest['cpu_binding']=binding
        context.manifest['files'][path.name]=hashlib.sha256(path.read_bytes()).hexdigest()
        context.manifest_path.write_text(json.dumps(context.manifest,indent=2)+'\n',encoding='utf-8')
        return binding
    functions=[f for f in context.functions if context.matches_body(f,proof['body'])]
    if len(functions)!=1: raise ValueError('expected one reviewed MMX capability query')
    function=functions[0]
    binding=dict(xbe_sha256=context.image['sha256'],body_sha256=proof['body']['sha256'],address=int(function['start'],16),
                 contract='cdecl, zero arguments, Boolean MMX capability of configured Xbox CPU')
    wrapper=('extern void pilot_cpu_mmx_available(void);\n'
             'extern void pilot_original_cpu_mmx_available(void);\n'
             f'void {function["name"]}(void) {{\n'
             '#ifdef PILOT_CPU_PROBE_NATIVE\n    pilot_cpu_mmx_available();\n'
             '#else\n    pilot_original_cpu_mmx_available();\n#endif\n}\n')
    return context.emit('cpu',function,'pilot_original_cpu_mmx_available',binding,wrapper)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ['xbe','output','symbols']: parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--profile',type=Path)
    args=parser.parse_args(); print(json.dumps(bind(args.xbe,args.output,args.symbols,args.profile)))
