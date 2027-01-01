// Run inside a directory prepared by seed. Pass the native csvzall binary.
const {chromium}=require('playwright-core');
const {spawn,execFileSync}=require('node:child_process');
const path=require('node:path');
const assert=require('node:assert/strict');
const exe=path.resolve(process.argv[2]);
async function measure(browser,file){
  const child=spawn(exe,['view',file,'--edit','--no-open','--startup-json'],{
    windowsHide:true,env:{...process.env,CSVZALL_HISTORY_DIR:path.resolve('store')}});
  const page=await browser.newPage({viewport:{width:1280,height:720}});
  page.setDefaultTimeout(15000);
  try {
    const url=await new Promise(resolve=>child.stdout.once('data',b=>resolve(JSON.parse(b.toString()).url)));
    await page.addInitScript(()=>{
      let last;
      window.maxGap=0;
      function frame(t){if(last)maxGap=Math.max(maxGap,t-last);last=t;requestAnimationFrame(frame);}
      requestAnimationFrame(frame);
    });
    const observed=page.waitForResponse(r=>r.url().endsWith('/api/history'));
    await page.goto(url);
    await page.waitForSelector('#grid .ag-cell');
    await observed;
    const times=await page.evaluate(async()=>{
      const tick=()=>new Promise(r=>requestAnimationFrame(r));
      const measureUntil=async(action,done)=>{
        const start=performance.now();
        action();
        while(!done()){await tick();if(performance.now()-start>12000)throw Error('timeout');}
        await tick();
        return Math.round(performance.now()-start);
      };
      const find=s=>document.querySelector('#history-panel '+s);
      const open=()=>document.querySelector('#file-history').click();
      const list=()=>measureUntil(open,()=>find('nav button'));
      const cold=await list();
      const count=document.querySelectorAll('#history-panel nav button').length;
      const first=find('nav button');
      find('[data-op=close]').click();
      await tick();
      const warm=await measureUntil(open,()=>find('nav button')!==first);
      const select=i=>measureUntil(()=>find('nav').children[i].click(),()=>find('.ag-cell')?.textContent);
      const preview=await select(0), switching=await select(1);
      return {count,cold,warm,preview,switching,maxGap};
    });
    let index=0;
    await page.route('**/api/history',async route=>{
      if(route.request().postDataJSON().action==='page'){
        const response=await route.fetch();
        await new Promise(r=>setTimeout(r,[350,200,0][index++]));
        await route.fulfill({response}).catch(()=>{});
      }else await route.continue();
    });
    await page.evaluate(async()=>{
      for(const b of [...document.querySelectorAll('#history-panel nav button')].slice(0,3)){
        b.click(); await new Promise(r=>setTimeout(r,40));
      }
    });
    await page.waitForTimeout(1200);
    const value=await page.locator('#history-panel .ag-cell').first().innerText();
    assert.equal(value,file==='small.csv'?'997':'183');
    assert(index>=3);
    if(process.platform==='win32')times.peakNative=Number(execFileSync('powershell.exe',['-NoProfile','-Command','(Get-Process -Id '+child.pid+').PeakWorkingSet64'],{windowsHide:true}));
    console.log(file,times);
    await page.screenshot({path:file+'.png'});
  }finally{child.kill();await page.close();}
}
(async()=>{
  const browser=await chromium.launch({channel:'chrome'});
  try{for(const file of ['small.csv','moved.csv'])await measure(browser,file);}
  finally{await browser.close();}
})().catch(e=>{console.error(e.message);process.exitCode=1});
