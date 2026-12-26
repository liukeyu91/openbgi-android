/* SPDX-License-Identifier: GPL-2.0-only */
#include <jni.h>
#include <limits.h>
#include "bgi/compat.h"
#include "bgi/version.h"
#include "bgi/os_posix.h"

JNIEXPORT jobjectArray JNICALL Java_org_openbgi_port_NativeProgramInspector_identify(
	JNIEnv* env,jclass type,jstring path,jbyteArray boot)
{
	const char* config=path?(*env)->GetStringUTFChars(env,path,NULL):NULL;
	jobjectArray result=NULL;
	(void)type;
	if(path && !config)return NULL;
	if(boot){
		jsize size=(*env)->GetArrayLength(env,boot);
		jbyte* data=size<=(jsize)COMPAT_MAX_PROGRAM?(*env)->GetByteArrayElements(env,boot,NULL):NULL;
		if(data){
			const char* selected=Compat_Configure(config,"auto",(const uint8_t*)data,(uint32_t)size);
			(*env)->ReleaseByteArrayElements(env,boot,data,JNI_ABORT);
			if(selected){
				jclass stringClass=(*env)->FindClass(env,"java/lang/String");
				if(stringClass)result=(*env)->NewObjectArray(env,2,stringClass,NULL);
				if(result){
					jstring profile=(*env)->NewStringUTF(env,selected);
					jstring product=profile?(*env)->NewStringUTF(env,Engine_ProductName()):NULL;
					if(product){
						(*env)->SetObjectArrayElement(env,result,0,product);
						(*env)->SetObjectArrayElement(env,result,1,profile);
					}
				}
			}
		}
	}
	if(config)(*env)->ReleaseStringUTFChars(env,path,config);
	return result;
}

JNIEXPORT jintArray JNICALL Java_org_openbgi_port_NativeProgramInspector_missingGlyphs(
	JNIEnv* env,jclass type,jstring family,jintArray codePoints)
{
	jint values[2048];
	uint32_t points[2048];
	(void)type;
	jsize count=(*env)->GetArrayLength(env,codePoints);
	if(count>2048)return NULL;
	(*env)->GetIntArrayRegion(env,codePoints,0,count,values);
	if((*env)->ExceptionCheck(env))return NULL;
	const char* name=(*env)->GetStringUTFChars(env,family,NULL);
	if(!name)return NULL;
	for(int i=0;i<count;i++)points[i]=(uint32_t)values[i];
	int missing=OsPosix_MissingGlyphs(name,points,count);
	(*env)->ReleaseStringUTFChars(env,family,name);
	if(missing<0)return NULL;
	for(int i=0;i<missing;i++)values[i]=(jint)points[i];
	jintArray output=(*env)->NewIntArray(env,missing);
	if(output)(*env)->SetIntArrayRegion(env,output,0,missing,values);
	return output;
}

JNIEXPORT jstring JNICALL Java_org_openbgi_port_NativeProgramInspector_configure(
	JNIEnv* env,jclass type,jstring path,jstring profile,jbyteArray boot)
{
	const char* p=NULL;
	const char* pref=NULL;
	jbyte* data=NULL;
	jsize size=0;
	const char* selected;
	jstring result=NULL;
	(void)type;
	if(path){p=(*env)->GetStringUTFChars(env,path,NULL);if(!p)goto done;}
	if(profile){pref=(*env)->GetStringUTFChars(env,profile,NULL);if(!pref)goto done;}
	if(boot){
		size=(*env)->GetArrayLength(env,boot);if(size>(jsize)COMPAT_MAX_PROGRAM)goto done;
		data=(*env)->GetByteArrayElements(env,boot,NULL);if(!data)goto done;
	}
	if(!(*env)->ExceptionCheck(env)) {
		selected=Compat_Configure(p,pref,(const uint8_t*)data,(uint32_t)size);
		if(selected)result=(*env)->NewStringUTF(env,selected);
	}
done:
	if(data)(*env)->ReleaseByteArrayElements(env,boot,data,JNI_ABORT);
	if(pref)(*env)->ReleaseStringUTFChars(env,profile,pref);
	if(p)(*env)->ReleaseStringUTFChars(env,path,p);
	return result;
}

JNIEXPORT jintArray JNICALL Java_org_openbgi_port_NativeProgramInspector_inspect(
	JNIEnv* env,jclass type,jbyteArray program)
{
	CompatResult_t result;
	/* old five fields + issues + codeReads + four v2 fields + evidence rows */
	jint values[10+COMPAT_MAX_ISSUES*3+COMPAT_MAX_EVIDENCE*6]={0};
	jbyte* data;
	jsize size;
	jintArray output;
	int i,count=5;
	(void)type;
	if(!program)return NULL;
	size=(*env)->GetArrayLength(env,program);
	if(size > (jsize)COMPAT_MAX_PROGRAM)return NULL;
	data=(*env)->GetByteArrayElements(env,program,NULL);
	if(!data)return NULL;
	values[0]=Compat_CheckProgram((const uint8_t*)data,(uint32_t)size,&result);
	(*env)->ReleaseByteArrayElements(env,program,data,JNI_ABORT);
	if(values[0]) {
		/* Validate counts before arithmetic/indexing or narrowing to Java ints.
		 * Evidence value is an unsigned 32-bit payload (including pointer bits). */
		if(result.count < 0 || result.count > COMPAT_MAX_ISSUES ||
			result.evidenceCount > COMPAT_MAX_EVIDENCE || result.evidenceCount > result.evidenceTotal ||
			result.instructions > INT_MAX || result.problems > INT_MAX || result.total > INT_MAX ||
			result.codeReads > INT_MAX || result.evidenceTotal > INT_MAX ||
			(size_t)result.count > (BGI_COUNTOF(values) - 10) / 3 ||
			(size_t)result.evidenceCount > (BGI_COUNTOF(values) - 10 - (size_t)result.count * 3) / 6)
			return NULL;
		for(i=0;i<result.count;++i)
			if(result.issues[i].opcode > INT_MAX || result.issues[i].offset > INT_MAX) return NULL;
		for(i=0;i<(int)result.evidenceCount;++i) {
			const CompatEvidence_t* e=&result.evidence[i];
			if(e->kind > INT_MAX || e->opcode > INT_MAX || e->offset > INT_MAX ||
				e->aux > INT_MAX || e->confidence > INT_MAX) return NULL;
		}
		values[1]=(jint)result.instructions;values[2]=(jint)result.problems;
		values[3]=(jint)result.total;values[4]=result.count;
		for(i=0;i<result.count;++i) {
			values[count++]=(jint)result.issues[i].opcode;
			values[count++]=(jint)result.issues[i].offset;
			values[count++]=result.issues[i].kind;
		}
		values[count++]=(jint)result.codeReads;
		values[count++]=(jint)COMPAT_EVIDENCE_MAGIC;
		values[count++]=(jint)COMPAT_EVIDENCE_VERSION;
		values[count++]=(jint)result.evidenceTotal;
		values[count++]=(jint)result.evidenceCount;
		for(i=0;i<(int)result.evidenceCount;++i) {
			const CompatEvidence_t* e=&result.evidence[i];
			values[count++]=(jint)e->kind;
			values[count++]=(jint)e->opcode;
			values[count++]=(jint)e->offset;
			/* Preserve all raw uint32_t bits without an out-of-range signed cast. */
			values[count++]=e->value <= INT_MAX ? (jint)e->value : -1 - (jint)(UINT32_MAX - e->value);
			values[count++]=(jint)e->aux;
			values[count++]=(jint)e->confidence;
		}
	}
	output=(*env)->NewIntArray(env,count);
	if(output)(*env)->SetIntArrayRegion(env,output,0,count,values);
	return output;
}

JNIEXPORT jstring JNICALL Java_org_openbgi_port_NativeProgramInspector_bootProduct(
	JNIEnv* env, jobject self, jbyteArray program)
{
	char product[64] = "";
	jsize size = (*env)->GetArrayLength(env,program);
	jbyte* bytes = size <= (jsize)COMPAT_MAX_PROGRAM ? (*env)->GetByteArrayElements(env,program,NULL) : NULL;
	if(bytes) {
		Compat_BootProduct((const uint8_t*)bytes,(uint32_t)size,product,sizeof product);
		(*env)->ReleaseByteArrayElements(env,program,bytes,JNI_ABORT);
	}
	return (*env)->NewStringUTF(env,product);
}

JNIEXPORT jint JNICALL Java_org_openbgi_port_NativeProgramInspector_slotFit(
	JNIEnv* env, jobject self, jbyteArray program)
{
	jsize size = (*env)->GetArrayLength(env,program);
	jbyte* bytes = size <= (jsize)COMPAT_MAX_PROGRAM ? (*env)->GetByteArrayElements(env,program,NULL) : NULL;
	if(!bytes) return 0;
	int fit = Compat_SlotFit((const uint8_t*)bytes,(uint32_t)size);
	(*env)->ReleaseByteArrayElements(env,program,bytes,JNI_ABORT);
	return fit;
}
