// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// Interactive WebView2 regression on an isolated, unenrolled test machine.
// Compile alongside the real host with /main:WindowTest and the same UI assets.
using System;
using System.Diagnostics;
using System.IO;
using System.Threading.Tasks;
using System.Windows.Forms;
using Microsoft.Web.WebView2.WinForms;

static class WindowTest {
    [STAThread]
    public static void Main() {
        if (!Environment.UserInteractive) throw new InvalidOperationException("Use a desktop session.");
        string home = Path.Combine(Path.GetTempPath(), "Xtrim-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(home);
        Environment.SetEnvironmentVariable("ProgramData", home);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        var window = (Form)Activator.CreateInstance(typeof(Xtrim), true);
        var view = (WebView2)window.Controls[0];
        window.Shown += async delegate {
            try {
                var run = Exercise(view);
                if (await Task.WhenAny(run,Task.Delay(TimeSpan.FromMinutes(2))) != run)
                    throw new TimeoutException("The renderer stopped responding.");
                await run;
                Environment.ExitCode=0;
            } catch (Exception ex) {
                Console.Error.WriteLine(ex);
                Environment.ExitCode=1;
            } finally {
                window.Dispose();
                Application.ExitThread();
            }
        };
        Environment.ExitCode=1;
        Application.Run(window);
        // Only state is queried. Never remove existing network data.
        string network=Path.Combine(home,"Xtrim");
        if (Directory.Exists(network) && Directory.GetFileSystemEntries(network).Length==0)
            Directory.Delete(network);
        if (Directory.GetFileSystemEntries(home).Length==0) Directory.Delete(home);
    }

    static async Task Exercise(WebView2 view) {
        while(view.CoreWebView2==null) await Task.Delay(50);
        var web=view.CoreWebView2;
        int polls=0, errors=0;
        web.ProcessFailed += (s,e)=>errors++;
        web.WebMessageReceived += (s,e)=>{
            if(e.TryGetWebMessageAsString().Contains("\"menu\"")) polls++;
        };
        while(polls==0) await Task.Delay(100);
        // In the 920 x 600 test window these points hit Join and Back.
        // Confirm the text input is active so missed clicks cannot pass.
        for(int i=0;i<100;i++) {
            string point=i%2==0 ? "\"x\":90,\"y\":370" : "\"x\":35,\"y\":27";
            foreach(string kind in new[]{"mousePressed","mouseReleased"}) {
                await web.CallDevToolsProtocolMethodAsync("Input.dispatchMouseEvent",
                    "{\"type\":\""+kind+"\","+point+",\"button\":\"left\",\"clickCount\":1}");
            }
            await Task.Delay(500);
            if(i%2==0) {
                await web.CallDevToolsProtocolMethodAsync("Input.insertText","{\"text\":\"测试🌍★é\"}");
                await Task.Delay(200);
                if(await web.ExecuteScriptAsync("document.activeElement.value==='测试🌍★é'")!="true")
                    throw new InvalidOperationException("Join field not updated at click "+i);
            }
            if(errors!=0) throw new InvalidOperationException("WebView2 process failure");
        }
        int before=polls;
        await Task.Delay(4500);
        if(polls<=before || errors!=0) throw new InvalidOperationException("Status refresh stopped");
        Console.WriteLine("PASS 100 clicks, 50 Unicode edits, "+polls+" menu updates");
    }
}
