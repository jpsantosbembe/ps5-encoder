// Dá nome às funções de um módulo do PS5 (exports pelo mapa de NIDs, stubs de import pela GOT) e descompila tudo.
// Uso (headless): -postScript NomearDescompilar.java <mapa.tsv de imports.py> <saida.c>
//@category PS5
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.SourceType;

import java.io.File;
import java.io.PrintWriter;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;

public class NomearDescompilar extends GhidraScript {
    private static String limpo(String s) {
        return s.replace('+', 'P').replace('-', 'M').replace('#', '_');
    }

    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        long delta = currentProgram.getImageBase().getOffset();  // o ELF começa em VA 0
        Map<Long, String> got = new HashMap<>();
        for (String l : Files.readAllLines(new File(a[0]).toPath())) {
            String[] p = l.split("\t", -1);
            if (p.length < 4) continue;
            long va = Long.parseLong(p[1], 16) + delta;
            String nid = p[2].split("#")[0];
            if (p[0].equals("import")) {
                String n = p[3].isEmpty() ? "imp_" + limpo(nid) : p[3];
                got.put(va, n);
                createLabel(toAddr(va), "got_" + n, true);
            } else {
                String n = p[3].isEmpty() ? "exp_" + limpo(nid) : p[3];
                Address ad = toAddr(va);
                disassemble(ad);
                Function f = getFunctionAt(ad);
                if (f == null) f = createFunction(ad, n);
                if (f != null) f.setName(n, SourceType.USER_DEFINED);
            }
        }
        // stubs de import: primeira instrução JMP [GOT]
        int stubs = 0;
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
            Instruction ins = getInstructionAt(f.getEntryPoint());
            if (ins == null || !ins.getMnemonicString().equals("JMP")) continue;
            for (Reference r : ins.getReferencesFrom()) {
                String n = got.get(r.getToAddress().getOffset());
                if (n != null) {
                    f.setName(n, SourceType.USER_DEFINED);
                    stubs++;
                }
            }
        }
        println("stubs nomeados: " + stubs);
        DecompInterface d = new DecompInterface();
        d.openProgram(currentProgram);
        int n = 0;
        try (PrintWriter w = new PrintWriter(a[1])) {
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                long va = f.getEntryPoint().getOffset() - delta;
                Instruction ins = getInstructionAt(f.getEntryPoint());
                if (ins != null && ins.getMnemonicString().equals("JMP") && got.containsKey(
                        ins.getReferencesFrom().length > 0 ? ins.getReferencesFrom()[0].getToAddress().getOffset() : -1L))
                    continue;  // stub de import
                DecompileResults r = d.decompileFunction(f, 120, monitor);
                w.println("// ==== " + f.getName() + " @ 0x" + Long.toHexString(va));
                if (r.decompileCompleted()) w.println(r.getDecompiledFunction().getC());
                else w.println("// falhou: " + r.getErrorMessage());
                n++;
            }
        }
        println("funções descompiladas: " + n);
    }
}
