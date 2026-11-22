package rv64

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funspec.AnyFunSpec

import java.nio.file.{Files, Path, Paths}
import scala.jdk.CollectionConverters._
import scala.util.matching.Regex

/** ChiselSim version of svsrc/isatest/main.cpp + run.py.
  *
  * It deliberately drives Core's instruction and data ports at cycle level:
  * reads are supplied on an accepting edge, stores commit only on valid/ready,
  * and a request is required to remain stable while backpressured.  The JSON
  * reader is intentionally small because the repository's ISA vector format is
  * fixed and needs no third-party Scala JSON dependency.
  */
class ISARegressionSpec extends AnyFunSpec with ChiselSim {
  private case class Case(name:String, ins:Vector[BigInt], retired:BigInt, x:Map[Int,BigInt], f:Map[Int,BigInt], memIn:Map[Int,Int], memOut:Map[Int,Int], flags:BigInt, frm:BigInt)
  private def number(s:String):BigInt = { val v=s.trim.stripPrefix("\"").stripSuffix("\""); if(v.startsWith("0x")) BigInt(v.drop(2),16) else BigInt(v) }
  private def section(text:String,key:String):String = {
    val at=text.indexOf("\""+key+"\""); if(at<0) return ""
    val start=text.indexWhere(_=='{',at); if(start<0) return ""
    var n=0; var i=start; while(i<text.length){if(text(i)=='{')n+=1 else if(text(i)=='}') {n-=1;if(n==0)return text.substring(start+1,i)};i+=1}; ""
  }
  private def arraySection(text:String,key:String):String = {
    val at=text.indexOf("\""+key+"\""); if(at<0) return ""
    val start=text.indexWhere(_=='[',at); if(start<0) return ""
    var n=0; var i=start; while(i<text.length){if(text(i)=='[')n+=1 else if(text(i)==']') {n-=1;if(n==0)return text.substring(start+1,i)};i+=1}; ""
  }
  private def values(text:String,prefix:String):Map[Int,BigInt] = {
    val r=("\\\""+prefix+"(\\d+)\\\"\\s*:\\s*(\\\"?0x[0-9a-fA-F]+\\\"?|\\d+)").r
    r.findAllMatchIn(text).map(m=>m.group(1).toInt->number(m.group(2))).toMap
  }
  private def memory(text:String,key:String):Map[Int,Int] = {
    // Values in the repository's JSON are quoted strings ("0xa0"), so both
    // sides of the pair tolerate optional quotes.
    val r="\\\"(0x[0-9a-fA-F]+|\\d+)\\\"\\s*:\\s*\\\"?(0x[0-9a-fA-F]+|\\d+)\\\"?".r
    r.findAllMatchIn(section(text,key)).map(m=>number(m.group(1)).toInt->number(m.group(2)).toInt).toMap
  }
  private def scalar(text:String,key:String,default:BigInt=0):BigInt = {
    val r=("\\\""+key+"\\\"\\s*:\\s*(\\\"?0x[0-9a-fA-F]+\\\"?|\\d+)").r
    r.findFirstMatchIn(text).map(m=>number(m.group(1))).getOrElse(default)
  }
  private def read(path:Path):Case = {
    val text=Files.readString(path); val inst="0x[0-9a-fA-F]+".r.findAllMatchIn(arraySection(text,"instructions")).map(m=>number(m.group(0))).toVector
    val name="\\\"name\\\"\\s*:\\s*\\\"([^\\\"]+)\\\"".r.findFirstMatchIn(text).map(_.group(1)).getOrElse(path.getFileName.toString)
    Case(name,inst,scalar(text,"expected_instret"),values(section(text,"expected_registers"),"x"),values(section(text,"expected_float_registers"),"f"),memory(text,"initial_memory"),memory(text,"expected_memory"),scalar(text,"expected_fflags"),scalar(text,"expected_frm"))
  }
  private def run(c:Case, waitCycles:Int, limit:Int):Unit = simulate(new Core) { dut =>
    val imem=Array.fill[BigInt](4096)(0x13); c.ins.zipWithIndex.foreach{case(v,i)=>imem(i)=v}; val mem=Array.fill[Byte](65536)(0); c.memIn.foreach{case(a,v)=>mem(a)=v.toByte}
    var pending:Option[(BigInt,BigInt,BigInt,Boolean)]=None; var waited=0; var steps=0
    dut.io.dmem_ready.poke(false.B); dut.io.dmem_rdata.poke(0.U(64.W)); dut.io.ifetch_inst.poke(0x13.U(32.W))
    while(dut.io.instret_count.peek().litValue<c.retired && !dut.io.error_pending.peek().litToBoolean && steps<limit) {
      val pc=dut.io.ifetch_addr.peek().litValue; require((pc&3)==0 && pc/4<imem.length,s"${c.name}: bad instruction address 0x${pc.toString(16)}")
      dut.io.ifetch_inst.poke(imem((pc/4).toInt).U(32.W)); dut.io.dmem_ready.poke(false.B); dut.io.dmem_rdata.poke(0.U(64.W))
      if(dut.io.dmem_valid.peek().litToBoolean) {
        val a=dut.io.dmem_addr.peek().litValue; require((a&7)==0 && a<=mem.length-8,s"${c.name}: bad data address 0x${a.toString(16)}")
        val req=(a,dut.io.dmem_wdata.peek().litValue,dut.io.dmem_wmask.peek().litValue,dut.io.dmem_write.peek().litToBoolean)
        pending.foreach(p=>require(p==req,s"${c.name}: request changed under backpressure")); pending=Some(req)
        val data=(0 until 8).foldLeft(BigInt(0)){(v,lane)=>v | (BigInt(mem(a.toInt+lane)&0xff)<<(lane*8))}; dut.io.dmem_rdata.poke(data.U); dut.io.dmem_ready.poke((waited>=waitCycles).B)
        if(waited>=waitCycles) { if(req._4) for(lane<-0 until 8 if ((req._3>>lane)&1)==1) mem(a.toInt+lane)=((req._2>>(lane*8))&0xff).toByte; pending=None; waited=0 } else waited+=1
      } else { require(pending.isEmpty,s"${c.name}: request dropped under backpressure"); waited=0 }
      dut.clock.step(); steps+=1
    }
    assert(!dut.io.error_pending.peek().litToBoolean,s"${c.name}: core error ${dut.io.error_code.peek().litValue}")
    assert(dut.io.instret_count.peek().litValue==c.retired,s"${c.name}: timeout, retired ${dut.io.instret_count.peek().litValue}/${c.retired}")
    c.x.foreach{case(i,v)=>assert(dut.io.registers(i).peek().litValue==v,s"${c.name}: x$i mismatch")}; c.f.foreach{case(i,v)=>assert(dut.io.float_registers(i).peek().litValue==v,s"${c.name}: f$i mismatch")}
    assert(dut.io.fflags.peek().litValue==c.flags,s"${c.name}: fflags mismatch"); assert(dut.io.frm.peek().litValue==c.frm,s"${c.name}: frm mismatch")
    c.memOut.foreach{case(a,v)=>assert((mem(a)&0xff)==v,s"${c.name}: memory[$a] mismatch")}
    println(f"[PASS] ${c.name}%-20s cycles=${dut.io.cycle_count.peek().litValue}%d instret=${c.retired}%d")
  }
  describe("Core ISA JSON regression") {
    it("executes repository isatest vectors selected by isa.filter") {
      val root=Paths.get(sys.props.getOrElse("isa.tests", "../isatest")); val glob=sys.props.getOrElse("isa.filter", "*.json"); val wait=sys.props.getOrElse("isa.memoryWait","0").toInt; val limit=sys.props.getOrElse("isa.maxCycles","20000").toInt
      val matcher=root.getFileSystem.getPathMatcher("glob:"+glob); val tests=Files.list(root).iterator.asScala.filter(p=>matcher.matches(p.getFileName)).toVector.sortBy(_.getFileName.toString)
      require(tests.nonEmpty,s"no ISA JSON tests in $root matching $glob"); tests.foreach(p=>run(read(p),wait,limit))
    }
  }
}
