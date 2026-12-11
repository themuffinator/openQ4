#!/usr/bin/env python3
"""Actual Interaction/native producer/reconciler integration; no native input or GUI.

Compiles the complete Interaction, NativeTextEditor, NativeTextDocument and text
models. Only Document's existing UTF-8/StateValue validation bodies are extracted
to avoid an unrelated JSON link. No fake native transaction/undo implementation.
"""
from pathlib import Path
import argparse,hashlib,json,os,re,subprocess,tempfile
from filesystem_case_segments import function_body
ROOT=Path(__file__).resolve().parents[2]
CORE=ROOT/'src/ui/retained'
def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler',default='clang++')
    parser.add_argument('--sanitize',action='store_true')
    parser.add_argument('--no-mutations',action='store_true')
    args=parser.parse_args();(ROOT/'.tmp').mkdir(exist_ok=True)
    msvc=Path(args.compiler).stem.lower() in ('cl','clang-cl')
    if msvc and args.sanitize:parser.error('Use the Clang/GCC driver for sanitizer mode')
    out=Path(tempfile.mkdtemp(prefix='number-native-',dir=ROOT/'.tmp'))
    env={**os.environ,'TEMP':str(out),'TMP':str(out),'TMPDIR':str(out)}
    names=['Interaction.h','Interaction.cpp','ScrollGeometry.h','ScrollGeometry.cpp','Document.h','Document.cpp','Vector.h','TextInput.h','TextInput.cpp',
           'TextEdit.h','TextEdit.cpp','TextEditCommand.h','NativeTextDocument.h','NativeTextDocument.cpp',
           'NativeTextEditor.h','NativeTextEditor.cpp','TextInputBroker.h','Input.h','Input.cpp','ColorText.h','ColorText.cpp']
    tests=['UiNumberNativeTest.cpp','UiNumberDraftTest.cpp','UiNumberSnapshotTest.cpp','UiValueInteractionTest.cpp','UiModalInteractionTest.cpp']
    paths=[CORE/n for n in names]+[ROOT/'tools/tests/native'/n for n in tests]+[Path(__file__),ROOT/'tools/tests/filesystem_case_segments.py']
    before={str(p.relative_to(ROOT)):sha(p) for p in paths}
    doc=(CORE/'Document.cpp').read_text(encoding='utf-8')
    valid=out/'valid.cpp';valid.write_text('#include "Interaction.h"\n#include <cmath>\nnamespace openq4::ui {\n'+
        function_body(doc,'bool Utf8(')+function_body(doc,'bool ValidStateValue(')+'}\n',encoding='utf-8',newline='\n')
    working=out/'Interaction.cpp';source=(CORE/'Interaction.cpp').read_text(encoding='utf-8');working.write_text(source,encoding='utf-8',newline='\n')
    # Without the JSON-backed Document, UiModalInteractionTest leaves out its
    # document-load contract (OPENQ4_UI_INTERACTION_ONLY); the Meson
    # openq4-ui-modal-interaction target links Document and runs it.
    flags=[args.compiler,'-std=c++20','-Wall','-Wextra','-Werror','-Wno-missing-field-initializers','-DOPENQ4_UI_INTERACTION_ONLY','-I',str(ROOT),'-I',str(CORE)]
    if msvc:
        # Keep iterator proxies out of the artificial global allocation sweep.
        # Debug-iterator functional coverage remains in the normal Meson test.
        flags=[args.compiler,'/nologo','/EHsc','/std:c++20','/W3','/WX','/MT',
               '/D_ITERATOR_DEBUG_LEVEL=0','/DOPENQ4_UI_INTERACTION_ONLY','/I'+str(ROOT),'/I'+str(CORE),
               '/Fo'+str(out)+os.sep,'/Fd'+str(out/'native.pdb')]
    if args.sanitize:flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-g0','-no-pie']
    core=[str(working),str(valid)]+[str(CORE/n) for n in ['ScrollGeometry.cpp','TextInput.cpp','TextEdit.cpp','NativeTextDocument.cpp','NativeTextEditor.cpp','Input.cpp','ColorText.cpp']]
    report={'passed':False,'scope':__doc__,'sources':before,'cases':[]}
    def run(cmd,name):
        r=subprocess.run(cmd,env=env,cwd=out,capture_output=True,text=True,encoding='utf-8',errors='replace')
        log=out/(name+'.log');log.write_text(r.stdout+r.stderr,encoding='utf-8');return r,log
    def case(name,test,mutant=False):
        binary=out/(name+'.exe');command=flags+core+[str(ROOT/'tools/tests/native'/test)]
        command+=['/Fe:'+str(binary)] if msvc else ['-o',str(binary)]
        r,log=run(command,name+'-compile');entry={'name':name,'command':command,'compile_exit':r.returncode,'compile_log_sha256':sha(log),'interaction_sha256':sha(working)};report['cases'].append(entry)
        if r.returncode:raise RuntimeError(r.stdout+r.stderr)
        r,log=run([str(binary)],name+'-run');entry.update(exit=r.returncode,run_log_sha256=sha(log),binary_sha256=sha(binary))
        if mutant:
            if not r.returncode or 'FAIL' not in r.stdout+r.stderr:raise RuntimeError('Mutation survived or did not reach a test assertion: '+name+'\n'+r.stdout+r.stderr)
            entry['rejected']=True
        else:
            if r.returncode:raise RuntimeError(r.stdout+r.stderr)
            entry['output']=r.stdout.strip();print(r.stdout.strip(),flush=True)
    mutations={
        'copy-independent-authority':('originNative = other.candidate ? other.originNative : parentNative;',
            'originNative = other.candidate ? other.originNative : parentNative; if(other.nativeModel){nativeModel=other.nativeModel->Clone(); candidate=false;}'),
        'ignore-adoption-origin':('current.barrier != expectedDrafts || native != expectedNative ||',
            '(void(expectedDrafts),void(expectedNative),false) ||'),
        'retain-adopted-native-view':('item.number->native.reset(); item.number->draftRevision = revision;',
            'item.number->draftRevision = revision;'),
        'reuse-spent-candidate':('MoveFields(prepared); prepared.authority = 0; return true;',
            'MoveFields(prepared); return true;'),
        'local-edit-native-bypass':('if (found->second.number->native) { error = "Retire the native Number binding before local editing";',
            'if (false) { error = "Retire the native Number binding before local editing";'),
        'unscoped-offer':('if (!expected.collectionOpen) { error = "Native Number offer requires a verified open collection";',
            'if (false) { error = "Native Number offer requires a verified open collection";'),
        'missing-protocol-stamp':('editor.draftRevision = revision;\n\tif (!PublishNumberNative', '(void)revision;\n\tif (!PublishNumberNative'),
        'early-stable-adoption':('editor.native = view; editor.identity.revision = editor.draftRevision = revision;',
            'editor.native = view; editor.buffer.ReplaceRange(0,editor.buffer.State().text.size(),view->presentation.text,error); editor.identity.revision = editor.draftRevision = revision;'),
        'forget-group-undo':('!retire && !editor.buffer.RestoreHistory(view->draft,view->history,view->policy,error)',
            '!retire && !editor.buffer.RestoreHistory(view->draft,{},view->policy,error)'),
        'native-range-loss':('number.nativePresentation = editor.native->presentation;',
            'number.nativePresentation = editor.native->presentation; number.nativePresentation->compositions.clear();'),
        'native-direction-loss':('number.nativePresentation = editor.native->presentation;',
            'number.nativePresentation = editor.native->presentation; number.nativePresentation->caret=number.nativePresentation->anchor;'),
        'false-settled-presentation':('number.nativeUnsettled = NativeUnsettled(*editor.native);','number.nativeUnsettled = false;'),
        'query-owner-relabel':('found->second.number->native->barrier.editor != expected ||','false ||'),
        'omit-reconciler-publication':('!nativeModel->Swap(expected,*prepared)', '(void(prepared),false)'),
        'detach-keeps-native-view':('if (!item.number) return;\n\tDropNumberNative(id,item);','if (!item.number) return;'),
    }
    try:
        for test in tests:case(test.removesuffix('.cpp'),test)
        if not args.no_mutations:
            for name,(old,new) in mutations.items():
                if source.count(old)!=1:raise RuntimeError('Mutation anchor is not unique: '+name)
                working.write_text(source.replace(old,new),encoding='utf-8',newline='\n')
                try:case(name,tests[0],True)
                finally:working.write_text(source,encoding='utf-8',newline='\n')
        report['passed']=True
    except Exception as e:report['failure']=str(e);print(e,flush=True)
    report['sources_unchanged']=before=={str(p.relative_to(ROOT)):sha(p) for p in paths}
    report['passed'] &= report['sources_unchanged'];report['validation_extraction_sha256']=sha(valid)
    result=out/'result.json';result.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');print(result,flush=True)
    return 0 if report['passed'] else 1
if __name__=='__main__':raise SystemExit(main())
