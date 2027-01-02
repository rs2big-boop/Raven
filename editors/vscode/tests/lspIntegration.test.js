const test=require('node:test'),assert=require('node:assert/strict'),Module=require('node:module');
const executable=process.env.RAVEN_LSP_TEST;const diagnostics=new Map();
class Range{constructor(...args){this.args=args;}}
const vscode={languages:{createDiagnosticCollection:()=>({clear(){diagnostics.clear();},delete(k){diagnostics.delete(String(k));},set(k,v){diagnostics.set(String(k),v);},dispose(){diagnostics.clear();}})},workspace:{workspaceFolders:[],getConfiguration:()=>({get:()=>undefined})},CompletionItem:class{constructor(label,kind){this.label=label;this.kind=kind;}},CompletionItemKind:{Text:1,Function:2,Variable:3,Class:4,Keyword:5},Range,TextEdit:{replace:(range,newText)=>({range,newText})},Hover:class{constructor(contents){this.contents=contents;}},MarkdownString:class{constructor(value){this.value=value;}},Diagnostic:class{constructor(range,message,severity){Object.assign(this,{range,message,severity});}},DiagnosticSeverity:{Error:0,Warning:1,Information:2},Uri:{parse:x=>x},Location:class{constructor(uri,range){Object.assign(this,{uri,range});}},SymbolInformation:class{constructor(name,kind,container,location){Object.assign(this,{name,kind,container,location});}}};
const old=Module._load;Module._load=function(request,...rest){if(request==='vscode')return vscode;return old.call(this,request,...rest);};const {RavenLanguageClient}=require('../out/lspClient');Module._load=old;
test('real Raven process through extension transport: diagnostics, hover, formatting, outline, change', {skip:!executable,timeout:20000},async()=>{const client=new RavenLanguageClient({appendLine(){}});try{assert.equal(await client.start(executable),true);const uri='file:///test-😀.rvn';const doc={languageId:'raven',uri:{toString:()=>uri},version:1,text:'fn f(){\r\nlet a="😀";println(a);\r\n}',getText(){return this.text;}};client.didOpen(doc);const completions=await client.completion(doc,{line:1,character:12});assert.ok(completions.some(x=>x.label==='arr_extend'));const hover=await client.hover(doc,{line:1,character:11});assert.ok(hover.contents.value.includes('println'));const edits=await client.formatting(doc);assert.equal(edits.length,1);assert.deepEqual(edits[0].range.args,[0,0,2,1]);assert.ok(edits[0].newText.includes('\r\n    let a="😀";'));const symbols=await client.symbols(doc);assert.equal(symbols[0].name,'f');doc.text='let bad:Number="wrong";println(bad);';doc.version=2;client.didChange(doc);await client.completion(doc,{line:0,character:0});assert.ok(diagnostics.get(uri).some(x=>x.message.includes('Type mismatch')&&x.severity===0));doc.text='';doc.version=3;client.didChange(doc);assert.deepEqual(await client.formatting(doc),[]);assert.deepEqual(diagnostics.get(uri),[]);client.didClose(doc);}finally{client.dispose();}});


test('document completions use open URI and current edits, not unrelated nested declarations', {skip:!executable,timeout:20000},async()=>{
    const client=new RavenLanguageClient({appendLine(){}});
    try{
        assert.equal(await client.start(executable),true);
        const doc={languageId:'raven',uri:{toString:()=>'file:///complete.rvn'},version:1,text:'let count=1;\nfn action(){let hidden=0;}\n// ignored\n',getText(){return this.text;}};
        client.didOpen(doc);
        let items=await client.completion(doc,{line:3,character:0});
        assert.equal(items.find(x=>x.label==='count').kind,vscode.CompletionItemKind.Variable);
        assert.equal(items.find(x=>x.label==='action').kind,vscode.CompletionItemKind.Function);
        assert.ok(!items.some(x=>x.label==='hidden'));
        assert.deepEqual(await client.completion(doc,{line:2,character:5}),[]);
        doc.text='let newName=1;\nfn partial(){let hidden=2;\n';doc.version=2;
        client.didChange(doc);
        items=await client.completion(doc,{line:2,character:0});
        assert.ok(items.some(x=>x.label==='newName'));
        assert.ok(items.some(x=>x.label==='partial'));
        assert.ok(items.some(x=>x.label==='arr_extend'));
        assert.ok(!items.some(x=>['count','action','hidden'].includes(x.label)));
        client.didClose(doc);
    }finally{client.dispose();}
});

test('formatter respects the editor indentation preference and preserves CRLF range', {skip:!executable,timeout:20000},async()=>{
    const client=new RavenLanguageClient({appendLine(){}});
    try{
        assert.equal(await client.start(executable),true);
        const doc={languageId:'raven',uri:{toString:()=>'file:///format.rvn'},version:1,text:'fn f(){\r\nlet a="😀";println(a);\r\n}',getText(){return this.text;}};
        client.didOpen(doc);
        const two=await client.formatting(doc,{tabSize:2,insertSpaces:true});
        assert.equal(two.length,1);assert.deepEqual(two[0].range.args,[0,0,2,1]);
        assert.equal(two[0].newText,'fn f(){\r\n  let a="😀";println(a);\r\n}');
        const tabs=await client.formatting(doc,{tabSize:8,insertSpaces:false});
        assert.equal(tabs.length,1);assert.deepEqual(tabs[0].range.args,[0,0,2,1]);
        assert.equal(tabs[0].newText,'fn f(){\r\n\tlet a="😀";println(a);\r\n}');
    }finally{client.dispose();}
});
