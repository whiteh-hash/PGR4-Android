package dev.whiteh.pgr4;

import android.content.Context;
import android.net.Uri;
import android.content.SharedPreferences;

import org.json.JSONObject;
import java.io.*;
import java.util.*;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Installs a user-supplied ARM64 Vulkan driver ZIP into private app storage. */
public final class GpuDriverManager {
    private static final String PREFS="pgr4_gpu";
    private static final long MAX_BYTES=350L*1024L*1024L;
    private GpuDriverManager() {}

    public static String selectedDir(Context c) {
        return c.getSharedPreferences(PREFS,0).getString("driver_dir",null);
    }
    public static String selectedName(Context c) {
        return c.getSharedPreferences(PREFS,0).getString("driver_name",null);
    }
    public static void useSystem(Context c) {
        c.getSharedPreferences(PREFS,0).edit().remove("driver_dir").remove("driver_name")
                .putString("driver_label","System").apply();
    }
    public static String label(Context c) {
        return c.getSharedPreferences(PREFS,0).getString("driver_label","System");
    }

    public static String importZip(Context context, Uri uri) {
        File base=new File(context.getFilesDir(),"gpu_drivers");
        File temp=new File(base,".installing");
        deleteTree(temp);
        if(!temp.mkdirs() && !temp.isDirectory()) return "No se pudo crear el almacenamiento privado.";
        long total=0; int entries=0;
        try(InputStream raw=context.getContentResolver().openInputStream(uri);
            ZipInputStream zip=new ZipInputStream(new BufferedInputStream(raw))) {
            if(raw==null) throw new IOException("No se pudo leer el ZIP.");
            ZipEntry e;
            byte[] buffer=new byte[131072];
            while((e=zip.getNextEntry())!=null) {
                if(++entries>10000) throw new IOException("El paquete contiene demasiados archivos.");
                String name=e.getName().replace('\\','/');
                if(name.startsWith("/") || name.matches("^[A-Za-z]:.*")) throw new IOException("Ruta ZIP no válida.");
                for(String part:name.split("/")) if(part.equals("..")) throw new IOException("Ruta ZIP insegura.");
                if(e.isDirectory()) { new File(temp,name).mkdirs(); continue; }
                File out=new File(temp,name);
                if(!out.getCanonicalPath().startsWith(temp.getCanonicalPath()+File.separator))
                    throw new IOException("Ruta ZIP fuera del paquete.");
                File parent=out.getParentFile(); if(parent!=null) parent.mkdirs();
                try(FileOutputStream stream=new FileOutputStream(out)) {
                    int n; while((n=zip.read(buffer))!=-1) {
                        total+=n; if(total>MAX_BYTES) throw new IOException("El driver supera 350 MB.");
                        stream.write(buffer,0,n);
                    }
                }
                zip.closeEntry();
            }
        } catch(Exception ex) { deleteTree(temp); return "ZIP rechazado: "+ex.getMessage(); }

        try {
            File[] all=temp.listFiles();
            if(all==null) throw new IOException("Paquete vacío.");
            File root=temp;
            if(all.length==1 && all[0].isDirectory()) root=all[0];
            JSONObject meta=null;
            File metaFile=find(root,"meta.json");
            if(metaFile!=null) {
                try(FileInputStream in=new FileInputStream(metaFile)) {
                    byte[] bytes=new byte[(int)Math.min(metaFile.length(),65536)];
                    int n=in.read(bytes); if(n>0) meta=new JSONObject(new String(bytes,0,n,"UTF-8"));
                }
            }
            String library=meta==null?null:meta.optString("libraryName",null);
            if(library==null || library.trim().isEmpty()) {
                List<File> libs=new ArrayList<>(); collectSo(root,libs);
                if(libs.size()!=1) throw new IOException("Incluye meta.json con libraryName o exactamente una biblioteca .so.");
                library=libs.get(0).getName();
            }
            if(library.contains("/") || !library.endsWith(".so")) throw new IOException("libraryName no válido.");
            File lib=find(root,library);
            if(lib==null || !isArm64Elf(lib)) throw new IOException("La biblioteca no es ELF ARM64 o no existe.");
            String title=meta==null?"Turnip":meta.optString("name","Turnip");
            String version=meta==null?"":meta.optString("driverVersion","");
            String folder=("turnip_"+title+"_"+version).replaceAll("[^A-Za-z0-9._-]","_");
            File dest=new File(base,folder); deleteTree(dest);
            if(!root.equals(temp)) {
                if(!root.renameTo(dest)) copyTree(root,dest);
                deleteTree(temp);
            } else if(!temp.renameTo(dest)) {
                copyTree(temp,dest); deleteTree(temp);
            }
            File finalLib=find(dest,library);
            if(finalLib==null || !isArm64Elf(finalLib)) throw new IOException("La biblioteca no quedó instalada correctamente.");
            String dir=finalLib.getParentFile().getAbsolutePath()+File.separator;
            SharedPreferences p=context.getSharedPreferences(PREFS,0);
            p.edit().putString("driver_dir",dir).putString("driver_name",library)
                    .putString("driver_label",title+(version.isEmpty()?"":" "+version)).apply();
            return "Turnip instalado: "+title+(version.isEmpty()?"":" "+version)+". Reinicia PGR4 para aplicarlo.";
        } catch(Exception ex) { deleteTree(temp); return "Driver rechazado: "+ex.getMessage(); }
    }

    private static boolean isArm64Elf(File f) throws IOException {
        try(RandomAccessFile r=new RandomAccessFile(f,"r")) {
            if(r.length()<20 || r.readUnsignedByte()!=0x7f || r.readUnsignedByte()!='E'
                    || r.readUnsignedByte()!='L' || r.readUnsignedByte()!='F' || r.readUnsignedByte()!=2) return false;
            r.seek(18); int lo=r.readUnsignedByte(), hi=r.readUnsignedByte();
            return (lo|(hi<<8))==183;
        }
    }
    private static File find(File dir,String name) {
        File[] fs=dir.listFiles(); if(fs==null)return null;
        for(File f:fs) { if(f.isFile()&&f.getName().equals(name))return f; if(f.isDirectory()){File x=find(f,name);if(x!=null)return x;} }
        return null;
    }
    private static void collectSo(File d,List<File> out) {
        File[] fs=d.listFiles();if(fs==null)return;
        for(File f:fs)if(f.isDirectory())collectSo(f,out);else if(f.getName().endsWith(".so"))out.add(f);
    }
    private static void copyTree(File from,File to)throws IOException {
        if(from.isDirectory()){if(!to.mkdirs()&&!to.isDirectory())throw new IOException("No se pudo crear carpeta.");File[] fs=from.listFiles();if(fs!=null)for(File f:fs)copyTree(f,new File(to,f.getName()));}
        else try(InputStream in=new FileInputStream(from);OutputStream out=new FileOutputStream(to)){byte[] b=new byte[65536];int n;while((n=in.read(b))!=-1)out.write(b,0,n);}
    }
    private static void deleteTree(File f) {
        if(f==null||!f.exists())return; if(f.isDirectory()){File[] fs=f.listFiles();if(fs!=null)for(File x:fs)deleteTree(x);} f.delete();
    }
}
