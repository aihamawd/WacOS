using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Drawing.Drawing2D;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;
class AerialSaver {
 const int W=1280,H=720,Bytes=W*H*3;
 static readonly string State=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),"Shell","Aerial");
 static readonly string AuthUxStateDir=@"F:\WacOS-AuthUX\state";
 static readonly string ResumeJsonPath=@"F:\WacOS-AuthUX\state\aerial-resume.json";
 static readonly string LockCacheDir=@"F:\WacOS-AuthUX\cache";
 static string Video,FFmpeg,initialWallpaper,VideoHash=""; static bool verify;
 static double DurationSec=0,ResumePtsSec=0; static long BaseFrameIndex=0,LastSavedFrame=-1;

 static string ComputeVideoHash(string p){
  try{
   var fi=new FileInfo(p);
   string raw=Path.GetFullPath(p).ToLowerInvariant()+"|"+(fi.Exists?fi.Length:0)+"|"+(fi.Exists?fi.LastWriteTimeUtc.Ticks:0);
   using(var sha=System.Security.Cryptography.SHA256.Create()){
    byte[] b=sha.ComputeHash(System.Text.Encoding.UTF8.GetBytes(raw));
    var sb=new System.Text.StringBuilder(b.Length*2);
    for(int i=0;i<b.Length;i++)sb.Append(b[i].ToString("x2"));
    return sb.ToString();
   }
  }catch{return "";}
 }
 static double ProbeDuration(string ffmpeg,string video){
  try{
   string ffprobe=Path.Combine(Path.GetDirectoryName(ffmpeg),"ffprobe.exe");
   if(!File.Exists(ffprobe))return 0;
   var p=new Process();
   p.StartInfo=new ProcessStartInfo(ffprobe,"-v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "+Q(video)){UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true};
   p.Start();
   string s=p.StandardOutput.ReadToEnd().Trim();
   p.WaitForExit(3000);
   double d;
   if(double.TryParse(s,System.Globalization.NumberStyles.Float,System.Globalization.CultureInfo.InvariantCulture,out d)&&d>0)return d;
  }catch{}
  return 0;
 }
 static string JsonEscape(string s){return (s??"").Replace("\\","\\\\").Replace("\"","\\\"");}
 static void LoadResumeState(){
  ResumePtsSec=0;BaseFrameIndex=0;LastSavedFrame=-1;
  try{
   if(!File.Exists(ResumeJsonPath))return;
   string json=File.ReadAllText(ResumeJsonPath,System.Text.Encoding.UTF8);
   var mh=System.Text.RegularExpressions.Regex.Match(json,"\"videoHash\"\\s*:\\s*\"([^\"]*)\"");
   var mp=System.Text.RegularExpressions.Regex.Match(json,"\"videoPath\"\\s*:\\s*\"([^\"]*)\"");
   var mpts=System.Text.RegularExpressions.Regex.Match(json,"\"lastPtsSec\"\\s*:\\s*([0-9]+(?:\\.[0-9]+)?)");
   var mfrm=System.Text.RegularExpressions.Regex.Match(json,"\"frameIndex\"\\s*:\\s*([0-9]+)");
   string oldHash=mh.Success?mh.Groups[1].Value:"";
   string oldPath=mp.Success?mp.Groups[1].Value.Replace("\\\\","\\"):"";
   bool same=(!string.IsNullOrEmpty(VideoHash)&&string.Equals(oldHash,VideoHash,StringComparison.OrdinalIgnoreCase))||
             (string.IsNullOrEmpty(oldHash)&&string.Equals(oldPath,Video,StringComparison.OrdinalIgnoreCase));
   if(!same)return;
   double pts=0;
   if(mpts.Success)double.TryParse(mpts.Groups[1].Value,System.Globalization.NumberStyles.Float,System.Globalization.CultureInfo.InvariantCulture,out pts);
   long frm=0;
   if(mfrm.Success)long.TryParse(mfrm.Groups[1].Value,out frm);
   if(DurationSec>3.0){
    if(pts<0||pts>=DurationSec-1.5){pts=0;frm=0;}
    else if(pts>DurationSec-2.0){pts=DurationSec-2.0;}
   }else if(pts<0){pts=0;frm=0;}
   ResumePtsSec=pts;
   BaseFrameIndex=frm>0?frm:(long)Math.Round(pts*24.0);
  }catch{ResumePtsSec=0;BaseFrameIndex=0;}
 }
 static void SaveResumeState(bool force){
  try{
   long curCount; lock(sync){curCount=count;}
   if(!force&&curCount==LastSavedFrame)return;
   double pts=ResumePtsSec+(curCount/24.0);
   long frm=BaseFrameIndex+curCount;
   if(DurationSec>3.0){
    pts=pts%DurationSec;
    if(pts>=DurationSec-1.5){pts=0;frm=0;}
   }
   Directory.CreateDirectory(AuthUxStateDir);
   string tmp=ResumeJsonPath+".tmp";
   string body="{\r\n"+
    "  \"videoPath\": \""+JsonEscape(Video)+"\",\r\n"+
    "  \"videoHash\": \""+JsonEscape(VideoHash)+"\",\r\n"+
    "  \"lastPtsSec\": "+pts.ToString("0.###",System.Globalization.CultureInfo.InvariantCulture)+",\r\n"+
    "  \"frameIndex\": "+frm.ToString(System.Globalization.CultureInfo.InvariantCulture)+",\r\n"+
    "  \"durationSec\": "+DurationSec.ToString("0.###",System.Globalization.CultureInfo.InvariantCulture)+",\r\n"+
    "  \"updatedUtc\": \""+DateTime.UtcNow.ToString("o",System.Globalization.CultureInfo.InvariantCulture)+"\"\r\n"+
    "}\r\n";
   File.WriteAllText(tmp,body,System.Text.Encoding.UTF8);
   File.Copy(tmp,ResumeJsonPath,true);
   try{File.Delete(tmp);}catch{}
   LastSavedFrame=curCount;
  }catch(Exception ex){try{Directory.CreateDirectory(@"F:\WacOS-AuthUX\logs");File.AppendAllText(@"F:\WacOS-AuthUX\logs\aerial-resume-error.log",DateTime.Now.ToString("s")+" SaveResumeState: "+ex.Message+"\r\n");}catch{}}
 }
 static void EnsureLockProxy(){
  try{
   if(string.IsNullOrEmpty(VideoHash)||string.IsNullOrEmpty(FFmpeg)||!File.Exists(FFmpeg))return;
   Directory.CreateDirectory(LockCacheDir);
   string tag=VideoHash.Length>=16?VideoHash.Substring(0,16):VideoHash;
   string dst=Path.Combine(LockCacheDir,tag+".mp4");
   if(File.Exists(dst)&&new FileInfo(dst).Length>102400)return;
   string tmp=Path.Combine(LockCacheDir,tag+".tmp.mp4");
   new System.Threading.Thread(()=>{
    try{
     var p=new Process();
     p.StartInfo=new ProcessStartInfo(FFmpeg,"-nostdin -hide_banner -loglevel error -y -i "+Q(Video)+" -an -sn -dn -vf "+Q("fps=24,scale=1280:720:flags=fast_bilinear,format=yuv420p")+" -c:v libx264 -preset veryfast -crf 26 -movflags +faststart "+Q(tmp)){UseShellExecute=false,CreateNoWindow=true};
     p.Start();
     p.WaitForExit(180000);
     if(p.ExitCode==0&&File.Exists(tmp)&&new FileInfo(tmp).Length>102400){
      File.Copy(tmp,dst,true);
      foreach(var f in Directory.GetFiles(LockCacheDir,"*.mp4"))if(!f.Equals(dst,StringComparison.OrdinalIgnoreCase)){try{File.Delete(f);}catch{}}
     }
     try{if(File.Exists(tmp))File.Delete(tmp);}catch{}
    }catch{}
   }){IsBackground=true}.Start();
  }catch{}
 }
 static object sync=new object();
 static byte[] latest; static Bitmap shown,lastPainted; static int shownIndex;
 static volatile bool stop,ended;
 static Process decoder; static Thread worker;
 static int count,displayed;
 static readonly string Root=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),"Pictures","Wallpapers macOS","Aerials","Live");
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool SystemParametersInfo(uint a,uint b,string c,uint d);
 [DllImport("user32.dll",EntryPoint="SystemParametersInfoW",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool GetWallpaper(uint a,uint b,StringBuilder c,uint d);
 static string CurrentWallpaper(){var s=new StringBuilder(32768);if(GetWallpaper(115,(uint)s.Capacity,s,0)&&s.Length>0)return s.ToString();try{using(var k=Registry.CurrentUser.OpenSubKey(@"Control Panel\Desktop")){return k==null?"":Convert.ToString(k.GetValue("WallPaper",""));}}catch{return "";}}
 static void QueueFrame(string path){
  var pending=Path.Combine(State,"pending-frame.txt");
  var temp=pending+"."+Guid.NewGuid().ToString("N")+".tmp";
  try{
   File.WriteAllLines(temp,new []{Path.GetFileName(path),Video,initialWallpaper??""},new UTF8Encoding(false));
   if(File.Exists(pending))File.Replace(temp,pending,null);else File.Move(temp,pending);
  }finally{if(File.Exists(temp))File.Delete(temp);}
 }
 [DllImport("user32.dll")] static extern IntPtr SetParent(IntPtr h,IntPtr parent);
 [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr h,int n);
 [DllImport("user32.dll")] static extern int SetWindowLong(IntPtr h,int n,int val);
 [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h,out RECT r);
 [StructLayout(LayoutKind.Sequential)] struct RECT {public int l,t,r,b;}
 static string Q(string s){if(s.Contains("\""))throw new ArgumentException("Invalid path");return "\""+s+"\"";}
 static bool Load(){
  var p=Path.Combine(State,"selection.txt");if(!File.Exists(p))return false;
  var s=File.ReadAllLines(p);if(s.Length!=2)return false;
  Video=Path.GetFullPath(s[0]);FFmpeg=Path.GetFullPath(s[1]);
  return Video.StartsWith(Path.GetFullPath(Root)+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase)&&
    Path.GetExtension(Video).Equals(".mov",StringComparison.OrdinalIgnoreCase)&&File.Exists(Video)&&
    Path.GetFileName(FFmpeg).Equals("ffmpeg.exe",StringComparison.OrdinalIgnoreCase)&&File.Exists(FFmpeg);
 }
 static Process StartDecoder(bool gpu,bool test,double seekSec){
  string opts=gpu?"-hwaccel cuda -hwaccel_output_format cuda ":"";
  string vf=gpu?"fps=24,scale_cuda=1280:720:format=nv12,hwdownload,format=nv12,format=bgr24":"fps=24,scale=1280:720:flags=fast_bilinear,format=bgr24";
  string seekArg=test?"-ss 2 ":(seekSec>0.05?"-ss "+seekSec.ToString("0.###",System.Globalization.CultureInfo.InvariantCulture)+" ":"-stream_loop -1 ");
  var p=new Process();p.StartInfo=new ProcessStartInfo(FFmpeg,"-nostdin -hide_banner -loglevel error "+opts+seekArg+"-re -i "+Q(Video)+" -an -sn -dn -vf "+Q(vf)+(test?" -frames:v 20":"")+" -f rawvideo -pix_fmt bgr24 pipe:1");
  p.StartInfo.UseShellExecute=false;p.StartInfo.CreateNoWindow=true;p.StartInfo.RedirectStandardOutput=true;p.StartInfo.RedirectStandardError=true;
  p.ErrorDataReceived+=(s,e)=>{};p.Start();p.BeginErrorReadLine();return p;
 }
 static bool ReadFrame(Stream s,byte[] b){int n=0;while(n<b.Length&&!stop){int k=s.Read(b,n,b.Length-n);if(k==0)return false;n+=k;}return n==b.Length;}
 static void Decode(){
  try{
   double seek=verify?2.0:ResumePtsSec;
   bool firstRun=true;
   while(!stop){
    int gotThisRun=0;
    for(int attempt=0;attempt<2&&!stop;attempt++){
     using(var p=StartDecoder(attempt==0,verify,seek)){
      lock(sync)decoder=p;
      try{
       var buf=new byte[Bytes];int got=0;
       while(!stop&&ReadFrame(p.StandardOutput.BaseStream,buf)){
        lock(sync){if(latest==null)latest=new byte[Bytes];Buffer.BlockCopy(buf,0,latest,0,Bytes);count++;}got++;
        if(!verify&&(count==1||(count%24)==0))SaveResumeState(false);
        if(verify&&got>=20)break;
       }
       if(got==0){try{Directory.CreateDirectory(@"F:\WacOS-AuthUX\logs");File.AppendAllText(@"F:\WacOS-AuthUX\logs\aerial-resume-error.log",DateTime.Now.ToString("s")+" attempt="+attempt+" got=0 exit="+p.HasExited+"\r\n");}catch{}}
      gotThisRun=got;
       if(got>0||stop)break;
      }finally{try{if(!p.HasExited)p.Kill();}catch{}lock(sync){decoder=null;}}
     }
    }
    if(verify||stop||gotThisRun==0)break;
    // Reached EOF after seeking; loop seamlessly from 0.
    firstRun=false;
    if(!firstRun){seek=0;ResumePtsSec=0;BaseFrameIndex=0;lock(sync){count=0;}}
   }
  }catch(Exception e){try{File.WriteAllText(Path.Combine(State,"decoder-error.txt"),e.Message);}catch{}}
  finally{ended=true;}
 }
 static Bitmap ToBitmap(byte[] bytes){
  var b=new Bitmap(W,H,PixelFormat.Format24bppRgb);
  var data=b.LockBits(new Rectangle(0,0,W,H),ImageLockMode.WriteOnly,PixelFormat.Format24bppRgb);
  try{for(int y=0;y<H;y++)Marshal.Copy(bytes,y*W*3,IntPtr.Add(data.Scan0,y*data.Stride),W*3);}finally{b.UnlockBits(data);}return b;
 }
 static void Halt(){stop=true;lock(sync){try{if(decoder!=null&&!decoder.HasExited)decoder.Kill();}catch{}}if(worker!=null)worker.Join(1500);if(!verify)SaveResumeState(true);}
 static void Freeze(){
  if(lastPainted==null||displayed==0)return;
  try{
   Directory.CreateDirectory(State);
   var path=Path.Combine(State,"Frozen-"+Guid.NewGuid().ToString("N")+".jpg");
   lastPainted.Save(path,ImageFormat.Jpeg);
   // Queue a normal desktop retry before touching SPI. Windows owns authentication.
   QueueFrame(path);
   File.WriteAllText(Path.Combine(State,"last-frame.txt"),path+"\n"+Video+"\n"+displayed);
   if(SystemParametersInfo(20,0,path,3)){
    foreach(var f in Directory.GetFiles(State,"Frozen-*.jpg"))if(!f.Equals(path,StringComparison.OrdinalIgnoreCase)){try{File.Delete(f);}catch{}}
   }
  }catch(Exception e){try{File.WriteAllText(Path.Combine(State,"freeze-error.txt"),e.Message);}catch{}}
 }
 [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h,IntPtr after,int x,int y,int cx,int cy,uint flags);
 [DllImport("user32.dll")] static extern bool InvalidateRect(IntPtr h,IntPtr rc,bool erase);
 class SettleView:Form{
  public Bitmap Frame;
  public SettleView(Rectangle bounds){
   FormBorderStyle=FormBorderStyle.None;StartPosition=FormStartPosition.Manual;Bounds=bounds;
   BackColor=Color.Black;ShowInTaskbar=false;TopMost=false;DoubleBuffered=true;
  }
  protected override bool ShowWithoutActivation{get{return true;}}
  protected override CreateParams CreateParams{
   get{
    var cp=base.CreateParams;
    cp.ExStyle|=0x00000080|0x00000020|0x08000000; // WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE
    return cp;
   }
  }
  protected override void OnPaint(PaintEventArgs e){
   base.OnPaint(e);var b=Frame;if(b==null)return;
   float scale=Math.Max(ClientSize.Width/(float)b.Width,ClientSize.Height/(float)b.Height);
   float w=b.Width*scale,h=b.Height*scale;
   e.Graphics.InterpolationMode=InterpolationMode.HighQualityBilinear;
   e.Graphics.DrawImage(b,(ClientSize.Width-w)/2,(ClientSize.Height-h)/2,w,h);
  }
 }
 static string RunSmoothSettleHandoff(string vid,string fallbackJpg){
  try{
   // 1. Immediately apply the lockscreen's exported frame so the desktop reflects it with zero delay.
   if(File.Exists(fallbackJpg))SystemParametersInfo(20,0,fallbackJpg,3);

   string sel=Path.Combine(State,"selection.txt");
   string ff="";
   if(File.Exists(sel)){var sl=File.ReadAllLines(sel);if(sl.Length>=2)ff=sl[1].Trim();}
   if(string.IsNullOrEmpty(ff)||!File.Exists(ff)||string.IsNullOrEmpty(vid)||!File.Exists(vid))return fallbackJpg;
   Video=Path.GetFullPath(vid);FFmpeg=Path.GetFullPath(ff);
   VideoHash=ComputeVideoHash(Video);
   DurationSec=ProbeDuration(FFmpeg,Video);
   LoadResumeState();
   string tag=VideoHash.Length>=16?VideoHash.Substring(0,16):VideoHash;
   string proxy=Path.Combine(LockCacheDir,tag+".mp4");
   string srcVideo=(File.Exists(proxy)&&new FileInfo(proxy).Length>102400)?proxy:Video;
   const int targetFrames=18;
   double startPts=ResumePtsSec;
   if(DurationSec>3.0&&startPts>DurationSec-2.0)startPts=0;

   // 2. Show a click-through bottom-level desktop overlay (NEVER send 0x052C / SetParent WorkerW on Win11).
   Bitmap initBmp=null;
   try{if(File.Exists(fallbackJpg)){using(var fs=new FileStream(fallbackJpg,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))initBmp=new Bitmap(fs);}}catch{}
   var views=new System.Collections.Generic.List<SettleView>();
   foreach(var sc in Screen.AllScreens){
    var v=new SettleView(sc.Bounds){Frame=initBmp};
    v.Show();
    SetWindowPos(v.Handle,(IntPtr)1/*HWND_BOTTOM*/,sc.Bounds.X,sc.Bounds.Y,sc.Bounds.Width,sc.Bounds.Height,0x0010|0x0040);
    views.Add(v);
   }
   Application.DoEvents();

   // 3. Stream-decode frames live with smooth cubic ease-out deceleration (~1.0s settle).
   var p=new Process();
   string seekArg=startPts>0.05?"-ss "+startPts.ToString("0.###",System.Globalization.CultureInfo.InvariantCulture)+" ":"";
   p.StartInfo=new ProcessStartInfo(FFmpeg,"-nostdin -hide_banner -loglevel error "+seekArg+"-i "+Q(srcVideo)+" -an -sn -dn -vf "+Q("fps=24,scale=1280:720:flags=fast_bilinear,format=bgr24")+" -frames:v "+targetFrames+" -f rawvideo -pix_fmt bgr24 pipe:1"){
    UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true
   };
   p.ErrorDataReceived+=(s,e)=>{};
   p.Start();p.BeginErrorReadLine();
   var buf=new byte[Bytes];
   Bitmap lastBmp=initBmp;
   int played=0;
   var sw=Stopwatch.StartNew();
   while(played<targetFrames){
    int got=0;
    while(got<Bytes){int k=p.StandardOutput.BaseStream.Read(buf,got,Bytes-got);if(k<=0)break;got+=k;}
    if(got<Bytes)break;
    Bitmap nextBmp=ToBitmap(buf);
    Bitmap prevBmp=lastBmp;
    lastBmp=nextBmp;
    foreach(var v in views){v.Frame=lastBmp;v.Invalidate();v.Update();}
    Application.DoEvents();
    if(prevBmp!=null&&prevBmp!=initBmp)prevBmp.Dispose();
    double t=(double)played/Math.Max(1,targetFrames-1);
    int targetMs=(int)Math.Round(32.0+128.0*t*t*t);
    int spent=(int)sw.ElapsedMilliseconds;
    if(targetMs>spent)Thread.Sleep(targetMs-spent);
    sw.Restart();
    played++;
   }
   try{if(!p.HasExited)p.Kill();}catch{}
   p.Dispose();

   string resultJpg=fallbackJpg;
   if(played>=2&&lastBmp!=null){
    string settledJpg=Path.Combine(State,"Frozen-settled-"+Guid.NewGuid().ToString("N")+".jpg");
    lastBmp.Save(settledJpg,ImageFormat.Jpeg);
    resultJpg=settledJpg;
    double settledPts=startPts+(played/24.0);
    if(DurationSec>3.0){settledPts=settledPts%DurationSec;if(settledPts>=DurationSec-1.5)settledPts=0;}
    ResumePtsSec=settledPts;BaseFrameIndex=(long)Math.Round(settledPts*24.0);lock(sync){count=0;}
    SaveResumeState(true);
    SystemParametersInfo(20,0,settledJpg,3);
    Thread.Sleep(100);
   }
   foreach(var v in views){v.Close();v.Dispose();}
   if(lastBmp!=null&&lastBmp!=initBmp)lastBmp.Dispose();
   if(initBmp!=null)initBmp.Dispose();
   InvalidateRect(IntPtr.Zero,IntPtr.Zero,true);
   return resultJpg;
  }catch{return fallbackJpg;}
 }

 class View:Form{
  bool preview; Point start; bool mouseReady;
  public View(Rectangle bounds,bool p){preview=p;FormBorderStyle=FormBorderStyle.None;StartPosition=FormStartPosition.Manual;Bounds=bounds;BackColor=Color.Black;ShowInTaskbar=false;TopMost=!p;DoubleBuffered=true;KeyPreview=true;}
  protected override void OnPaint(PaintEventArgs e){
   base.OnPaint(e);var b=shown;if(b==null)return;
   float scale=Math.Max(ClientSize.Width/(float)b.Width,ClientSize.Height/(float)b.Height);
   float w=b.Width*scale,h=b.Height*scale;
   e.Graphics.InterpolationMode=InterpolationMode.HighQualityBilinear;
   e.Graphics.DrawImage(b,(ClientSize.Width-w)/2,(ClientSize.Height-h)/2,w,h);
   if(lastPainted!=null&&lastPainted!=shown)lastPainted.Dispose();lastPainted=shown;displayed=shownIndex;
  }
  protected override void OnKeyDown(KeyEventArgs e){if(!preview)Application.Exit();}
  protected override void OnMouseDown(MouseEventArgs e){if(!preview)Application.Exit();}
  protected override void OnMouseMove(MouseEventArgs e){if(preview)return;if(!mouseReady){start=Cursor.Position;mouseReady=true;return;}var pt=Cursor.Position;if(Math.Abs(pt.X-start.X)+Math.Abs(pt.Y-start.Y)>12)Application.Exit();}
 }
 [STAThread] static int Main(string[] args){
  Directory.CreateDirectory(State);string arg=args.Length>0?args[0].ToLowerInvariant():"/c";
  if(arg=="--build-proxy"&&args.Length>=2){
   try{
    Video=Path.GetFullPath(args[1]);
    var p=Path.Combine(State,"selection.txt");
    if(File.Exists(p)){var s=File.ReadAllLines(p);if(s.Length>=2)FFmpeg=Path.GetFullPath(s[1]);}
    if(!string.IsNullOrEmpty(FFmpeg)&&File.Exists(FFmpeg)&&File.Exists(Video)){
     VideoHash=ComputeVideoHash(Video);
     Directory.CreateDirectory(LockCacheDir);
     string tag=VideoHash.Length>=16?VideoHash.Substring(0,16):VideoHash;
     string dst=Path.Combine(LockCacheDir,tag+".mp4");
     if(!File.Exists(dst)||new FileInfo(dst).Length<102400){
      string tmp=Path.Combine(LockCacheDir,tag+".tmp.mp4");
      var pr=new Process();
      pr.StartInfo=new ProcessStartInfo(FFmpeg,"-nostdin -hide_banner -loglevel error -y -i "+Q(Video)+" -an -sn -dn -vf "+Q("fps=24,scale=1280:720:flags=fast_bilinear,format=yuv420p")+" -c:v libx264 -preset veryfast -crf 26 -movflags +faststart "+Q(tmp)){UseShellExecute=false,CreateNoWindow=true};
      pr.Start();
      pr.WaitForExit(600000);
      if(pr.ExitCode==0&&File.Exists(tmp)&&new FileInfo(tmp).Length>102400){
       File.Copy(tmp,dst,true);
       foreach(var f in Directory.GetFiles(LockCacheDir,"*.mp4"))if(!f.Equals(dst,StringComparison.OrdinalIgnoreCase)){try{File.Delete(f);}catch{}}
      }
      try{if(File.Exists(tmp))File.Delete(tmp);}catch{}
     }
    }
   }catch{}
   return 0;
  }
  if(arg=="--apply-handoff"){
   try{
    string pf=Path.Combine(State,"pending-frame.txt");
    if(!File.Exists(pf))return 0;
    string[] lines=File.ReadAllLines(pf,new UTF8Encoding(false));
    if(lines.Length>=1&&!string.IsNullOrEmpty(lines[0])){
     string fn=Path.GetFileName(lines[0].Trim());
     string jpg=Path.Combine(State,fn);
     if(File.Exists(jpg)){
      string vid=lines.Length>=2?lines[1].Trim():"";
      Func<string,bool> isAerialWp=w=>!string.IsNullOrEmpty(w)&&(w.IndexOf(@"\Shell\Aerial\Frozen-",StringComparison.OrdinalIgnoreCase)>=0||w.IndexOf(@"\Wallpapers macOS\Aerials\",StringComparison.OrdinalIgnoreCase)>=0);
      bool updatedAny=false;
      string curWp=CurrentWallpaper();
      if(isAerialWp(curWp)){
       string settled=RunSmoothSettleHandoff(vid,jpg);
       if(!string.IsNullOrEmpty(settled)&&File.Exists(settled))jpg=settled;
       File.WriteAllText(Path.Combine(State,"last-frame.txt"),jpg+"\n"+vid+"\n0");
       // Update Virtual Desktops (Spaces) that use an Aerial wallpaper; preserve Spaces with custom wallpapers.
       try{
        using(var vdRoot=Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops\Desktops",true)){
         if(vdRoot!=null){
          foreach(var sub in vdRoot.GetSubKeyNames()){
           using(var dk=vdRoot.OpenSubKey(sub,true)){
            if(dk==null)continue;
            string wp=Convert.ToString(dk.GetValue("Wallpaper",""));
            if(isAerialWp(wp)){dk.SetValue("Wallpaper",jpg,RegistryValueKind.String);updatedAny=true;}
           }
          }
         }
        }
       }catch{}
       if(SystemParametersInfo(20,0,jpg,3))updatedAny=true;
      }else{
       // Active desktop has a custom non-Aerial wallpaper; still sync any other Aerial-bound Spaces silently.
       try{
        using(var vdRoot=Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops\Desktops",true)){
         if(vdRoot!=null){
          foreach(var sub in vdRoot.GetSubKeyNames()){
           using(var dk=vdRoot.OpenSubKey(sub,true)){
            if(dk==null)continue;
            string wp=Convert.ToString(dk.GetValue("Wallpaper",""));
            if(isAerialWp(wp)){dk.SetValue("Wallpaper",jpg,RegistryValueKind.String);updatedAny=true;}
           }
          }
         }
        }
       }catch{}
      }
      if(updatedAny){
       foreach(var f in Directory.GetFiles(State,"Frozen-*.jpg"))if(!f.Equals(jpg,StringComparison.OrdinalIgnoreCase)){try{File.Delete(f);}catch{}}
       try{File.Delete(pf);}catch{}
      }
     }
    }
   }catch{}
   return 0;
  }
  verify=arg=="--verify";
  if(verify){
   if(args.Length!=4)return 2;Video=args[1];FFmpeg=args[2];byte[] first=null,last=null;
   worker=new Thread(Decode);worker.IsBackground=true;worker.Start();
   var sw=Stopwatch.StartNew();
   while(!ended&&sw.ElapsedMilliseconds<30000){lock(sync){if(latest!=null){if(first==null)first=(byte[])latest.Clone();last=(byte[])latest.Clone();}}Thread.Sleep(20);}
   Halt();lock(sync){last=latest??last;}
   if(first==null||last==null||count<2)return 3;
   bool changed=false;for(int i=0;i<first.Length;i+=997)if(first[i]!=last[i]){changed=true;break;}
   using(var bmp=ToBitmap(last))bmp.Save(args[3],ImageFormat.Png);
   File.WriteAllText(args[3]+".txt","frames="+count+"; changed="+changed+"; width="+W+"; height="+H);
   return changed?0:4;
  }
  if(arg.StartsWith("/c")||arg.StartsWith("-c")){MessageBox.Show("Choose an Apple Aerial in WacOS Settings > Wallpaper > Live wallpaper.","WacOS Aerial");return 0;}
  bool prev=arg.StartsWith("/p")||arg.StartsWith("-p");
  if(!prev&&arg!="/s"&&arg!="-s")return 1;
  if(!Load())return 1;
  VideoHash=ComputeVideoHash(Video);
  DurationSec=ProbeDuration(FFmpeg,Video);
  LoadResumeState();
  if(!prev)EnsureLockProxy();
  initialWallpaper=CurrentWallpaper();
  Application.EnableVisualStyles();Application.SetCompatibleTextRenderingDefault(false);
  var views=new System.Collections.Generic.List<View>();
  if(prev){
   long h;string v=arg.Contains(":")?arg.Substring(arg.IndexOf(':')+1):args.Length>1?args[1]:"";
   if(!long.TryParse(v,out h)||h==0)return 1;
   var parent=new IntPtr(h);RECT r;if(!GetClientRect(parent,out r))return 1;
   var f=new View(new Rectangle(0,0,r.r,r.b),true);SetParent(f.Handle,parent);SetWindowLong(f.Handle,-16,(GetWindowLong(f.Handle,-16)&~unchecked((int)0x80000000))|0x40000000);views.Add(f);
  }else{foreach(var s in Screen.AllScreens)views.Add(new View(s.Bounds,false));Cursor.Hide();}
  worker=new Thread(Decode);worker.IsBackground=true;worker.Start();
  using(var timer=new System.Windows.Forms.Timer()){
   timer.Interval=42;int lastCount=0;
   timer.Tick+=(s,e)=>{Bitmap b=null;lock(sync){if(count!=lastCount){b=ToBitmap(latest);lastCount=count;}}if(b!=null){var old=shown;shown=b;shownIndex=lastCount;foreach(var f in views)f.Invalidate();if(old!=null&&old!=lastPainted)old.Dispose();}if(ended&&count==0)Application.Exit();};
   foreach(var f in views)f.Show();timer.Start();
   try{Application.Run();}finally{timer.Stop();Halt();if(!prev)Freeze();if(lastPainted!=null&&lastPainted!=shown)lastPainted.Dispose();if(shown!=null)shown.Dispose();if(!prev)Cursor.Show();}
  }
  return 0;
 }
}
